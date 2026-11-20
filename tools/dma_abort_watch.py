"""Halt only on CPU writes of ABORT to the LCD host DMA channels (M1c).

REVIEWER ONLY: connects to the board through the XDS110 and halts it.
Run via tools/run.bat:

    tools/run.bat <ccxml> <spi_screen.out> <stop_flag> [max_halts] [minutes] [linked|plain]

Flash with `scripts/flash.ps1 -Serial <probe> -Debug` first. Connecting
resets the M33 (CCS GEL "Reset M33 after connection"), so the app boots fresh
under the debugger; join Wi-Fi and start the load after the RUNNING line.

The DWT uses two linked pairs (ARMv8-M DWT_FUNCTION.MATCH; on this M33
FUNCTION.ID shows data-value support on COMP1/COMP3 only):
  COMP0 = CH<tx> TCTL2, MATCH 0b1101 (data address with value, writes), trigger only
  COMP1 = 2 (DMA_CMD_ABORT), MATCH 0b1011 (linked data value), debug event
  COMP2/COMP3 = the same for CH<rx>.
Job starts write RUN (1) to the same registers about 500 times a second;
these pairs ignore them, so LVGL timing is untouched until an ABORT. "plain"
halts on every write (sanity check only).

Firmware monitor mode (CC35_DMA_TRACE) cannot do this on CC35xx: without the
TI debug token DAUTHSTATUS=0xaa (all debug disabled), and with it DEMCR.SDME=1
routes DebugMonitor to the Secure world. See docs/m1c-dma-abort.md.
"""
import os
import re
import sys
import time
import traceback

DWT_COMP = lambda i: 0xE0001020 + 16 * i
DWT_FUNC = lambda i: 0xE0001028 + 16 * i
DEMCR = 0xE000EDFC
DMA_CMD_ABORT = 2
WORD = 2 << 10          # DATAVSIZE = word
DEBUG_EVENT = 1 << 4    # ACTION = debug event (halt under halting debug)


def tctl2(channel):
    return 0x41A01010 + channel * 0x1000


def dwt_words(mode="linked", tx=0, rx=1):
    """(address, value) DWT writes, in order, excluding the initial clear."""
    out = []
    for addr_index, channel in ((0, tx), (2, rx)):
        out.append((DWT_COMP(addr_index), tctl2(channel)))
        if mode == "plain":
            out.append((DWT_FUNC(addr_index), 0b0101 | DEBUG_EVENT | WORD))
        else:
            out.append((DWT_COMP(addr_index + 1), DMA_CMD_ABORT))
            out.append((DWT_FUNC(addr_index), 0b1101 | WORD))
            out.append((DWT_FUNC(addr_index + 1), 0b1011 | DEBUG_EVENT | WORD))
    return out


def symbolize(pc, symbols):
    """symbols: sorted [(address, name)]. Returns 'name+0xoff' or '?'."""
    best = None
    for address, name in symbols:
        if address > pc:
            break
        best = (address, name)
    return "%s+0x%x" % (best[1], pc - best[0]) if best else "?"


def main(argv):
    ccxml, out, flag = argv[1], argv[2], argv[3]
    max_halts = int(argv[4]) if len(argv) > 4 else 4
    minutes = float(argv[5]) if len(argv) > 5 else 15
    mode = argv[6] if len(argv) > 6 else "linked"
    from scripting import initScripting

    ds = initScripting()
    ds.setScriptingTimeout(20000)
    ds.configure(ccxml)
    session = ds.openSession(re.compile(".*APP_MCU.*"))

    def rd(a):
        return int(session.memory.read(a, 1)[0])

    def wr(a, v):
        session.memory.write(a, [v])

    def ev(expr):
        try:
            return int(session.expressions.evaluate(expr))
        except Exception:
            return None

    def cstr(addr):
        raw = b"".join(rd(addr + 4 * k).to_bytes(4, "little") for k in range(4))
        return raw.split(b"\0")[0].decode("ascii", "replace")

    def report(n, t0):
        pc, lr = int(session.registers.read("PC")), int(session.registers.read("LR"))
        xpsr = int(session.registers.read("xPSR"))
        msp, psp = int(session.registers.read("MSP")), int(session.registers.read("PSP"))
        funcs = [rd(DWT_FUNC(i)) for i in range(4)]  # reading clears MATCHED
        print("HALT %d t=%.1fs PC=0x%08x LR=0x%08x xPSR=0x%08x IPSR=%d MSP=0x%08x PSP=0x%08x" % (
            n, time.time() - t0, pc, lr, xpsr, xpsr & 0x1FF, msp, psp), flush=True)
        print("  DWT matched=" + "".join(str((f >> 24) & 1) for f in funcs), flush=True)
        for ch in (0, 1):
            b = 0x41A01000 + ch * 0x1000
            print("  CH%d STA=0x%08x TSTA=0x%08x TCTL=0x%08x" % (ch, rd(b), rd(b + 0x14), rd(b + 0x0C)), flush=True)
        print("  SPI1 IMASK=0x%08x RIS=0x%08x DMACR=0x%08x STA=0x%08x" % (
            rd(0x41230044), rd(0x41230048), rd(0x41230114), rd(0x41230160)), flush=True)
        cur = ev("(int)pxCurrentTCB")
        if cur:
            name = ev("(int)((TCB_t*)%d)->pcTaskName" % cur)
            print("  current task=%s" % (cstr(name) if name else "?"), flush=True)
        if xpsr & 0x1FF:
            frame = [rd(psp + 4 * k) for k in range(8)]
            print("  interrupted thread frame r0-r3,r12,lr,pc,xpsr = " +
                  " ".join("%08x" % w for w in frame), flush=True)
        print("  resolve PCs with tiarmnm -n build/fw/spi_screen.out", flush=True)

    halts, t0 = 0, time.time()
    try:
        session.target.connect()
        session.symbols.load(out)
        wr(DEMCR, rd(DEMCR) | (1 << 24))  # TRCENA
        for i in range(4):
            wr(DWT_FUNC(i), 0)
        for address, value in dwt_words(mode):
            wr(address, value)
        for i in range(4):
            print("  DWT%d COMP=0x%08x FUNCTION=0x%08x" % (i, rd(DWT_COMP(i)), rd(DWT_FUNC(i))), flush=True)
        session.target.run(False)
        print("RUNNING mode=%s; waiting for halts" % mode, flush=True)
        deadline = t0 + minutes * 60
        while halts < max_halts and time.time() < deadline and not os.path.exists(flag):
            time.sleep(0.2)
            if session.target.isHalted():
                halts += 1
                report(halts, t0)
                if halts < max_halts:
                    session.target.run(False)
        print("STOP halts=%d elapsed=%.0fs" % (halts, time.time() - t0), flush=True)
    except Exception:
        traceback.print_exc()
    finally:
        try:
            for i in range(4):
                wr(DWT_FUNC(i), 0)
            if session.target.isHalted():
                session.target.run(False)
            session.target.disconnect()
        except Exception:
            traceback.print_exc()
        ds.shutdown()
        print("DMA WATCH DONE", flush=True)


if __name__ == "__main__":
    main(sys.argv)
