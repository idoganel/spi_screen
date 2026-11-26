# Attach to the M33 and dump memory words without running the core first, so state left
# by an earlier (plain) start can be read. Needs the core in debug mode (Toolbox
# programming_and_debug or debug), which leaves it halted at resetISR.
#
# C:\ti\ccs2100\ccs\scripting\python\run.bat tools\ccs_peek.py ^
#     <abs path>\firmware\cc35xx\ccs\cc35x1e_xds110.ccxml 0x2000FE00:128 0x607FF000:32
import re, sys, traceback
from scripting import initScripting

CCXML = sys.argv[1]
RANGES = [(int(a, 0), int(n, 0)) for a, n in (arg.split(":") for arg in sys.argv[2:])]

ds = initScripting()
ds.setScriptingTimeout(20000)
ds.configure(CCXML)
session = ds.openSession(re.compile(".*APP_MCU.*"))
try:
    session.target.connect()
    print("connected; halted =", session.target.isHalted())
    if not session.target.isHalted():
        session.target.halt()
    print("PC", hex(session.registers.read("PC")), "SP", hex(session.registers.read("SP")))
    for addr, count in RANGES:
        for base in range(0, count, 8):
            try:
                words = session.memory.read(addr + 4 * base, min(8, count - base))
                if not isinstance(words, (list, tuple)):
                    words = [words]
                print("%08x:" % (addr + 4 * base), " ".join("%08x" % (w & 0xFFFFFFFF) for w in words))
            except Exception as e:
                print("%08x: read failed: %s" % (addr + 4 * base, str(e)[:120]))
                break
except Exception:
    traceback.print_exc()
finally:
    try:
        session.target.disconnect()
    except Exception:
        pass
    ds.shutdown()
