# Walk startup by breakpoints and report where the M33 stops (PC, SP, call stack).
# The core must be in debug mode first (Toolbox programming_and_debug or debug),
# which leaves it halted at resetISR. A free-running core may become unhaltable
# (-2062) once it idles, hence breakpoints instead of run/sleep/halt.
#
# Ported from doom_cc35 tools/ccs_probe.py (see docs/doom-reuse.md).
# 1. powershell -ExecutionPolicy Bypass -File scripts/flash.ps1 -Debug
#    (Toolbox programming_and_debug: opens non-secure debug, core halted at resetISR)
# 2. C:\ti\ccs2100\ccs\scripting\python\run.bat tools\ccs_probe.py ^
#     <abs path>\firmware\cc35xx\ccs\cc35x1e_xds110.ccxml <abs path>\build\fw\spi_screen.out ^
#     main,cc35_app,lvport_task,input_task
# Breakpoints are any symbols in the .out; pick the ones around the hang.
import re, sys, traceback
from scripting import initScripting

CCXML, OUT = sys.argv[1], sys.argv[2]
BPS = sys.argv[3].split(",")

ds = initScripting()
ds.setScriptingTimeout(8000)
ds.configure(CCXML)
session = ds.openSession(re.compile(".*APP_MCU.*"))

def where(tag):
    pc = session.registers.read("PC")
    print(tag, "PC", hex(pc), "SP", hex(session.registers.read("SP")))
    try:
        for f in session.callstack.fetch()["frames"][:6]:
            sl = f.get("sourceLine") or {}
            print("   ", f.get("functionName"), f.get("pc"), str(sl.get("path", "")).split("\\")[-1], sl.get("line"))
    except Exception as e:
        print("   callstack failed:", e)

try:
    session.target.connect()
    session.symbols.load(OUT)
    print("connected; halted =", session.target.isHalted())
    if not session.target.isHalted():
        session.target.halt()
    where("start")
    for b in BPS:
        try:
            session.breakpoints.add(b)
        except Exception as e:
            print("bp", b, "failed:", str(e)[:100])
    for i in range(len(BPS) + 4):
        try:
            session.target.run()
        except Exception as e:
            print("run", i, "did not halt within timeout:", type(e).__name__)
            session.target.halt()
            where("forced-halt")
            print("   CFSR", session.memory.read(0xE000ED28, 1), "HFSR", session.memory.read(0xE000ED2C, 1))
            break
        where("halt%d" % i)
except Exception:
    traceback.print_exc()
finally:
    try:
        session.breakpoints.removeAll()
        session.target.run(False)
        session.target.disconnect()
    except Exception:
        pass
    ds.shutdown()
