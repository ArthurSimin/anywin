#!/usr/bin/env python3 -I
"""D3D11 (DXVK) benchmark, anywin vs Wine: the same tests/d3d11_dxvk_probe.c exe and the same DXVK d3d11.dll /
dxgi.dll under both, on the same display and Vulkan driver.

Usage: python3 -I tests/bench_d3d11.py [runs] [--xvfb]
  default: the current $DISPLAY and the host's default Vulkan driver (the GPU)
  --xvfb:  a private Xvfb display and Mesa's software Vulkan driver (lavapipe)
Needs: build/anywin, tests/d3d11_dxvk.sh run once (exe and DXVK DLLs in build/d3d11_dxvk), wine.
Wine runs with a fresh WINEPREFIX (initialized once, not timed) and a throw-away HOME, DXVK loaded as native
d3d11 / dxgi; every run starts with no wineserver.

Per run, from the probe's "bench" mode (600 frames of 1000 constant-buffer updates + draws, sync interval 0,
then 6 s of single-draw frames with vsync):
  first frame   launch -> first frame presented (output polled every 2 ms)
  throughput    CPU time of all the program's processes per frame of the throughput phase, and its fps
  steady        CPU of all processes during the vsync phase (% of one core), RSS / PSS of all processes
"""
import os, sys, time, shutil, signal, statistics as st, subprocess as sp, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
args = [a for a in sys.argv[1:] if not a.startswith("--")]
RUNS = int(args[0]) if args else 5
XVFB = "--xvfb" in sys.argv
SRC = os.path.join(ROOT, "build/d3d11_dxvk")
AW = os.path.join(ROOT, "build/anywin")
FRAMES, DRAWS = 600, 1000
TICK = os.sysconf("SC_CLK_TCK")
TMP = tempfile.mkdtemp(prefix="awbench3d.")
HOME = os.path.join(TMP, "home")
os.makedirs(HOME + "/.config")
PFX = os.path.join(TMP, "pfx")
BID = "awbench3d%d" % os.getpid()
ENV = dict(os.environ, HOME=HOME, WINEPREFIX=PFX, WINEDEBUG="-all", BENCH_ID=BID, DXVK_LOG_LEVEL="warn",
           WINEDLLOVERRIDES="d3d11,dxgi=n;mscoree,mshtml=d", XDG_CONFIG_HOME=HOME + "/.config")
xvfb = None
if XVFB:
    lvp = [p for p in ("/usr/share/vulkan/icd.d/lvp_icd.json", "/usr/share/vulkan/icd.d/lvp_icd.x86_64.json")
           if os.path.exists(p)]
    if not lvp:
        sys.exit("no lavapipe ICD")
    ENV.update(DISPLAY=":96", VK_DRIVER_FILES=lvp[0], VK_ICD_FILENAMES=lvp[0])
    xvfb = sp.Popen(["Xvfb", ":96", "-screen", "0", "1280x720x24", "-nolisten", "tcp"], stdout=sp.DEVNULL,
                    stderr=sp.DEVNULL)
    time.sleep(1)


def pids():
    out = []
    for p in os.listdir("/proc"):
        if not p.isdigit():
            continue
        try:
            if ("BENCH_ID=%s\0" % BID).encode() in open("/proc/%s/environ" % p, "rb").read():
                out.append(int(p))
        except OSError:
            pass
    return out


def mem(ps):
    rss = pss = 0
    for p in ps:
        try:
            for l in open("/proc/%d/smaps_rollup" % p):
                if l.startswith("Rss:"):
                    rss += int(l.split()[1])
                elif l.startswith("Pss:"):
                    pss += int(l.split()[1])
        except OSError:
            pass
    return rss / 1024, pss / 1024


def cpu(ps):
    t = 0
    for p in ps:
        try:
            f = open("/proc/%d/stat" % p).read().rsplit(")", 1)[1].split()
            t += int(f[11]) + int(f[12])
        except OSError:
            pass
    return t / TICK


def killall(wine):
    for p in pids():
        try:
            os.kill(p, signal.SIGKILL)
        except OSError:
            pass
    if wine:
        sp.run(["wineserver", "-k"], env=ENV, capture_output=True)
    time.sleep(0.5)


def wait_line(of, text, t0, limit=120):
    while True:
        try:
            if text in open(of).read():
                return time.time()
        except OSError:
            pass
        if time.time() - t0 > limit:
            raise SystemExit("timeout waiting for %r in %s" % (text, of))
        time.sleep(0.002)


def one_run(cmd, cwd, wine):
    killall(wine)
    of = os.path.join(TMP, "out.txt")
    with open(of, "w") as f:
        t0 = time.time()
        pr = sp.Popen(cmd, cwd=cwd, env=ENV, stdout=f, stderr=sp.DEVNULL, start_new_session=True)
        first = (wait_line(of, "first frame", t0) - t0) * 1000
        wait_line(of, "throughput start", t0)
        c0 = cpu(pids())
        wait_line(of, "throughput end", t0)
        c1 = cpu(pids())
        line = [l for l in open(of).read().splitlines() if l.startswith("throughput end")][0].split()
        frames, ms = int(line[2]), float(line[3])
        wait_line(of, "steady start", t0)
        time.sleep(1)
        ps = pids()
        rss, pss = mem(ps)
        s0 = cpu(ps)
        time.sleep(4)
        s1 = cpu(pids())
        wait_line(of, "steady end", t0)
        adapter = [l.strip() for l in open(of).read().splitlines() if "adapter:" in l]
        try:
            pr.wait(30)
        except sp.TimeoutExpired:
            pass
    killall(wine)
    global ADAPTER
    ADAPTER[cmd[0]] = adapter[0] if adapter else "?"
    return dict(first_ms=first, fps=frames * 1000 / ms, cpu_ms_frame=(c1 - c0) * 1000 / frames,
                steady_cpu_pct=(s1 - s0) / 4 * 100, rss_mb=rss, pss_mb=pss, procs=len(ps))


ADAPTER = {}


def du(path):
    tot = 0
    for dp, dn, fn in os.walk(path):
        for n in fn:
            try:
                tot += os.lstat(os.path.join(dp, n)).st_size
            except OSError:
                pass
    return tot


def main():
    exe = os.path.join(SRC, "d3d11_dxvk.exe")
    for f in ("d3d11_dxvk.exe", "d3d11.dll", "dxgi.dll"):
        if not os.path.exists(os.path.join(SRC, f)):
            sys.exit("run tests/d3d11_dxvk.sh first (%s missing)" % f)
    # anywin: relink into the temp dir (same exe and DLLs)
    awdir = os.path.join(TMP, "aw")
    os.makedirs(awdir)
    for f in ("d3d11_dxvk.exe", "d3d11.dll", "dxgi.dll"):
        shutil.copy(os.path.join(SRC, f), awdir)
    t = time.time()
    sp.run([AW, os.path.join(awdir, "d3d11_dxvk.exe"), "-o", os.path.join(awdir, "d3d11_dxvk")], check=True,
           capture_output=True)
    relink_ms = (time.time() - t) * 1000
    elf = os.path.join(awdir, "d3d11_dxvk")
    # Wine: its own copy, prefix initialized once
    wdir = os.path.join(TMP, "wine")
    os.makedirs(wdir)
    for f in ("d3d11_dxvk.exe", "d3d11.dll", "dxgi.dll"):
        shutil.copy(os.path.join(SRC, f), wdir)
    t = time.time()
    sp.run(["wineboot", "-i"], env=ENV, capture_output=True)
    sp.run(["wineserver", "-w"], env=ENV, capture_output=True)
    prefix_s = time.time() - t
    wine_ver = sp.run(["wine", "--version"], env=ENV, capture_output=True, text=True).stdout.strip()

    res = {"anywin": [], "wine": []}
    for i in range(RUNS):
        res["anywin"].append(one_run([elf, "bench", str(FRAMES), str(DRAWS)], awdir, False))
        res["wine"].append(one_run(["wine", "d3d11_dxvk.exe", "bench", str(FRAMES), str(DRAWS)], wdir, True))
        print("run %d: anywin %s\n       wine   %s" % (i + 1, res["anywin"][-1], res["wine"][-1]), flush=True)
    for k, v in ADAPTER.items():
        print("%s: %s" % (os.path.basename(k), v))

    wine_bin = sp.run(["sh", "-c", "command -v wine"], capture_output=True, text=True).stdout.strip()
    wroot = os.path.dirname(os.path.dirname(os.path.realpath(wine_bin)))
    wine_inst = du(os.path.join(wroot, "lib/wine")) + du(os.path.join(wroot, "share/wine")) + sum(
        os.path.getsize(os.path.join(wroot, "bin", b)) for b in os.listdir(os.path.join(wroot, "bin"))
        if b.startswith("wine") and os.path.isfile(os.path.join(wroot, "bin", b)))
    app = sum(os.path.getsize(os.path.join(wdir, f)) for f in ("d3d11_dxvk.exe", "d3d11.dll", "dxgi.dll"))
    med = lambda k, n: st.median(r[k] for r in res[n])
    print("\n%d runs each, medians; Wine: %s; %s" % (RUNS, wine_ver, "Xvfb + lavapipe" if XVFB else
                                                    "DISPLAY=%s, default Vulkan driver" % ENV.get("DISPLAY")))
    print("| | anywin | Wine |\n|---|---|---|")
    rows = [("Time to first frame", "first_ms", "%.0f ms"), ("Throughput phase, fps", "fps", "%.1f"),
            ("CPU per frame (1000 draws), all processes", "cpu_ms_frame", "%.2f ms"),
            ("CPU at vsync, all processes", "steady_cpu_pct", "%.1f %%"),
            ("Memory, RSS (all processes)", "rss_mb", "%.1f MB"), ("Memory, PSS (all processes)", "pss_mb", "%.1f MB"),
            ("Processes", "procs", "%d")]
    for label, k, fmt in rows:
        print("| %s | %s | %s |" % (label, fmt % med(k, "anywin"), fmt % med(k, "wine")))
    print("| On disk | %.1f MB, one ELF (exe and DLLs inside) | exe + DLLs (%.1f MB) + Wine (%.0f MB) + prefix (%.0f MB) |"
          % (os.path.getsize(elf) / 1e6, app / 1e6, wine_inst / 1e6, du(PFX) / 1e6))
    print("| One-time setup | relink %.0f ms | prefix init %.1f s |" % (relink_ms, prefix_s))
    killall(True)
    if xvfb:
        xvfb.kill()
    shutil.rmtree(TMP, ignore_errors=True)


main()
