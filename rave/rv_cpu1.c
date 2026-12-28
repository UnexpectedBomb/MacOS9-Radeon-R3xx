/*
 * rv_cpu1.c -- R3xx RAVE 1.0d1, hardware run 33: the second CPU kept busy while a process has a draw context ("cpu1"
 * in the prefs). Included by rv_main.c after rv_gl.c: DrawPrivateNew starts the keeper, DrawPrivateDelete (the last
 * context) and R3RaveTerm stop it.
 *
 * WHY. Hardware run 32 measured the FW800's memory about 50% slower to answer
 * than the FW400's (a load from a 64 MB chain 349.9 ns against 235.5), with the same CPUs, caches, clocks and DIMM
 * timings, and found one lever: on the FW800 alone, while an MP task on the second CPU read memory, a load on the first
 * went from 312.9 to 261.2 ns and its reads from 301 to 372 MB/s (on the FW400 the same task cost 10%, as contention
 * should); and while an MP task there read only the time base, the FW800's 10 Hz interrupt-level work took about 167 us
 * instead of about 300 [measured, run 32: R3xx CPU Probe parts 5, 6 and 6b]. OS 9 does not nap an idle 7455: NanoKernel
 * v2.28's idle byte for PVR 0x8001 is 0x1b, a doze, and a 745x has no doze bit [read: ROM 10.2.1's NanoKernel at
 * 0x115D, and ELN's NKProcFlagsTbl.s]. So what the idle task does there that costs the first CPU is not known. The
 * FW800's MP library also reports 3 processors scheduled, the FW400's 2 [measured, run 32]. Run 33 tries the simplest
 * lever in RTCW: the second CPU kept in an MP task that touches no memory. R3xx CPU Probe 0.1d2's part 6c measures the
 * same loop alone.
 *
 * WHAT. "cpu1 1": with two or more processors, the process's first draw context starts one MP task of weight 1 (the
 * blue task has 200, the idle task 1 [read: ELN's NKOpaque.a]). It does integer arithmetic in its registers, reads a
 * flag in its own cache line about every half microsecond, and calls MPYield every millisecond. The last context's
 * deletion, or the process's end, stops it. "cpu1 2" starts it with one processor too (a test, for QEMU). No line, or
 * "cpu1 0": nothing at all. The MP library is found at run time (GetSharedLibrary, FindSymbol, then
 * _MPIsFullyInitialized, as Multiprocessing.h requires of a library prepared explicitly), so the engine imports nothing
 * new and still loads where the library is absent. The connection is kept until R3RaveTerm: FindSymbol takes no
 * reference of its own.
 *
 * SAFETY. The task touches only its stack and its control block (32-byte aligned: the stop flag and the settings in one
 * cache line, written before the start and once at the stop; the task's results in the next, written at its start and
 * at its end), calls only MPYield, and logs nothing: the start and the stop, at task level, log for it. Its code is this
 * fragment's, so it must have ended before the fragment goes. The stop sets the flag and waits up to 100 ms for the
 * task's termination message, then calls MPTerminateTask and waits 100 ms more, and logs which ended it. Nothing below
 * task level calls in here (DrawPrivateNew checks; context deletion and the CFM termination routine are task level).
 */

#define kKpYieldUs  1000UL              /* MPYield this often */
#define kKpGapUs    10UL                /* a pass this long after the one before: the task did not run meanwhile */
#define kKpSpin     64                  /* passes of the register loop between two flag reads: about 0.4 us at 1.25 GHz */
#define kKpStartUs  20000UL             /* the start waits this long to see the task run */
#define kKpStopUs   100000UL            /* the stop waits this long for the task's end, twice at most */

typedef struct {
    volatile UInt32 stop;               /* cache line 0: the blue task's (the settings before the start, the flag once) */
    UInt32 yieldTb, gapTb, spare0[5];
    volatile UInt32 running;            /* cache line 1: the task's own (1 once it runs, 2 once its loop is left) */
    UInt32 passesLo, passesHi, lifeLo, lifeHi, gapLo, gapHi, gaps, yields, sink, spare1[6];
} RvKeep;

/* the MP library's routines, found at run time. The first kKpNeed must be there; the rest are only logged without */
enum { kKpInit, kKpProcs, kKpQNew, kKpQDel, kKpTaskNew, kKpTaskEnd, kKpWeight, kKpYield, kKpWait, kKpNeed,
       kKpSched = kKpNeed, kKpInfo, kKpType, kKpSyms };
static const char *const kKpNames[kKpSyms] = { "_MPIsFullyInitialized", "MPProcessors", "MPCreateQueue", "MPDeleteQueue",
    "MPCreateTask", "MPTerminateTask", "MPSetTaskWeight", "MPYield", "MPWaitOnQueue", "MPProcessorsScheduled",
    "MPExtractTaskState", "MPSetTaskType" };
typedef Boolean   (*KpInitFn)(void);
typedef ItemCount (*KpCountFn)(void);
typedef OSStatus  (*KpQNewFn)(MPQueueID *);
typedef OSStatus  (*KpQDelFn)(MPQueueID);
typedef OSStatus  (*KpTaskNewFn)(TaskProc, void *, ByteCount, MPQueueID, void *, void *, MPTaskOptions, MPTaskID *);
typedef OSStatus  (*KpTaskEndFn)(MPTaskID, OSStatus);
typedef OSStatus  (*KpWeightFn)(MPTaskID, MPTaskWeight);
typedef void      (*KpYieldFn)(void);
typedef OSStatus  (*KpWaitFn)(MPQueueID, void **, void **, void **, Duration);
typedef OSStatus  (*KpInfoFn)(MPTaskID, MPTaskStateKind, void *);
typedef OSStatus  (*KpTypeFn)(MPTaskID, OSType);

static struct {
    CFragConnectionID conn;
    Ptr sym[kKpSyms];
    Boolean tried, ok;
} gKp;
static UInt8     gKeepRaw[sizeof(RvKeep) + 32];
static RvKeep   *gKeep = NULL;          /* in gKeepRaw, on 32 bytes, while a task runs */
static MPTaskID  gKeepTask = NULL;
static MPQueueID gKeepQ = NULL;
static UInt32    gKeepN = 0;            /* keepers started in this process */
static Boolean   gKeepFailed = false, gKeepSaidOne = false;

/* once a process: the library and its routines; false (and logged) if it cannot be used */
static Boolean KpLib(void)
{
    Str255 nm, err;
    Ptr mainAddr = NULL, p;
    CFragSymbolClass cls;
    OSErr e;
    int i;
    if (gKp.tried) return gKp.ok;
    gKp.tried = true;
    C2P("MPLibrary", nm);
    err[0] = 0;
    e = GetSharedLibrary(nm, kPowerPCCFragArch, kReferenceCFrag, &gKp.conn, &mainAddr, err);
    if (e != noErr) {
        gKp.conn = 0;
        LogF("cpu1: the multiprocessing library is not here (GetSharedLibrary %d): no keeper", (int)e);
        return false;
    }
    for (i = 0; i < kKpSyms; i++) {
        C2P(kKpNames[i], nm);
        p = NULL;
        e = FindSymbol(gKp.conn, nm, &p, &cls);
        gKp.sym[i] = e == noErr ? p : NULL;
        if (!gKp.sym[i] && i < kKpNeed) {
            LogF("cpu1: the multiprocessing library has no %s (FindSymbol %d): no keeper", kKpNames[i], (int)e);
            return false;
        }
    }
    if (!((KpInitFn)gKp.sym[kKpInit])()) {
        LogF("cpu1: _MPIsFullyInitialized says the multiprocessing library is not usable: no keeper");
        return false;
    }
    gKp.ok = true;
    return true;
}

/* R3RaveTerm, after the stop: the library's connection back (only when no task of ours may still run) */
static void KpClose(void)
{
    if (gKp.conn && !gKeepTask) {
        OSErr e = CloseConnection(&gKp.conn);
        if (e != noErr) LogF("cpu1: CloseConnection on the multiprocessing library: %d", (int)e);
    }
    gKp.conn = 0;
    gKp.ok = false;
}

/* the keeper's work between two flag reads: dependent integer operations, all in registers */
static UInt32 KpSpin(UInt32 a)
{
    UInt32 b = a ^ 0x5BD1E995UL;
    int i;
    for (i = 0; i < kKpSpin; i++) {
        a += b;
        b ^= a;
        a = (a << 5) | (a >> 27);
        b += 0x9E3779B9UL;
        a ^= b;
        b = (b << 11) | (b >> 21);
    }
    return a ^ b;
}

/* the MP task. It runs on the second CPU while the blue task runs on the first. Only its stack and *k; only MPYield */
static OSStatus KeepEntry(void *arg)
{
    RvKeep *k = (RvKeep *)arg;
    KpYieldFn yield = (KpYieldFn)gKp.sym[kKpYield];
    UInt32 yieldTb = k->yieldTb, gapTb = k->gapTb;
    UInt32 t0, prev, now, d, lastYield, acc = 0x12345678UL;
    UInt32 passesLo = 0, passesHi = 0, lifeLo = 0, lifeHi = 0, gapLo = 0, gapHi = 0, gaps = 0, yields = 0;
    __asm__ volatile("mftb %0" : "=r"(t0));
    prev = lastYield = t0;
    k->running = 1;
    while (!k->stop) {
        acc = KpSpin(acc);
        __asm__ volatile("mftb %0" : "=r"(now));
        d = now - prev;                 /* (each step is short, so the 32-bit time base's wrap does not matter) */
        if ((lifeLo += d) < d) lifeHi++;
        if (d >= gapTb) {
            gaps++;
            if ((gapLo += d) < d) gapHi++;
        }
        prev = now;
        if (++passesLo == 0) passesHi++;
        if (now - lastYield >= yieldTb) {
            yield();
            yields++;
            __asm__ volatile("mftb %0" : "=r"(now));
            d = now - prev;             /* a yield that let another task run is time this task did not run */
            if ((lifeLo += d) < d) lifeHi++;
            if (d >= gapTb) {
                gaps++;
                if ((gapLo += d) < d) gapHi++;
            }
            prev = lastYield = now;
        }
    }
    k->passesLo = passesLo;
    k->passesHi = passesHi;
    k->lifeLo = lifeLo;
    k->lifeHi = lifeHi;
    k->gapLo = gapLo;
    k->gapHi = gapHi;
    k->gaps = gaps;
    k->yields = yields;
    k->sink = acc;
    __asm__ volatile("sync" : : : "memory");
    k->running = 2;
    return noErr;
}

/* a time base count as microseconds, and a share in tenths of a percent, for the log (the formatter has no %f; a double
 * becomes an integer through long, as everywhere in the engine: no libgcc routine is linked) */
static double KpUs(UInt32 hi, UInt32 lo)
{
    return ((double)hi * 4294967296.0 + (double)lo) * gUsPerTB;
}

static void KpPct(char *o, int cap, double part, double whole)
{
    UInt32 t = whole > 0.0 && part >= 0.0 ? (UInt32)(long)(1000.0 * part / whole + 0.5) : 0;
    (void)RvFmt(o, cap, "%lu.%lu%%", (unsigned long)(t / 10), (unsigned long)(t % 10));
}

/* DrawPrivateNew, once the context is linked: the keeper, if the prefs ask and none runs */
static void KeepStart(const RvCtx *c)
{
    RvKeep *k;
    OSStatus e, we, te = 0;
    AbsoluteTime t0;
    UInt32 n, sched, us = 0;
    if (gKeepTask || gPrefCpu1 == 0 || gKeepFailed) return;
    if (!KpLib()) { gKeepFailed = true; return; }
    n = (UInt32)((KpCountFn)gKp.sym[kKpProcs])();
    sched = gKp.sym[kKpSched] ? (UInt32)((KpCountFn)gKp.sym[kKpSched])() : 0;
    if (n < 2 && gPrefCpu1 != 2) {
        if (!gKeepSaidOne) {
            gKeepSaidOne = true;
            LogF("cpu1: %lu processor(s) here: no keeper (\"cpu1 2\" starts one anyway: a test)", (unsigned long)n);
        }
        return;
    }
    k = (RvKeep *)(((UInt32)gKeepRaw + 31UL) & ~31UL);
    memset(k, 0, sizeof(*k));
    k->yieldTb = gUsPerTB > 0.0 ? (UInt32)(long)((double)kKpYieldUs / gUsPerTB) : 41659UL;
    k->gapTb = gUsPerTB > 0.0 ? (UInt32)(long)((double)kKpGapUs / gUsPerTB) : 417UL;
    if (k->gapTb < 2) k->gapTb = 2;
    __asm__ volatile("sync" : : : "memory");
    e = ((KpQNewFn)gKp.sym[kKpQNew])(&gKeepQ);
    if (e != noErr) {
        gKeepQ = NULL;
        gKeepFailed = true;
        LogF("cpu1: MPCreateQueue failed (%ld): no keeper", (long)e);
        return;
    }
    e = ((KpTaskNewFn)gKp.sym[kKpTaskNew])(KeepEntry, k, 16384, gKeepQ, NULL, NULL, 0, &gKeepTask);
    if (e != noErr) {
        OSStatus qe = ((KpQDelFn)gKp.sym[kKpQDel])(gKeepQ);
        gKeepTask = NULL;
        gKeepQ = NULL;
        gKeepFailed = true;
        LogF("cpu1: MPCreateTask failed (%ld; MPDeleteQueue %ld): no keeper", (long)e, (long)qe);
        return;
    }
    gKeep = k;
    gKeepN++;
    we = ((KpWeightFn)gKp.sym[kKpWeight])(gKeepTask, 1);
    if (gKp.sym[kKpType]) te = ((KpTypeFn)gKp.sym[kKpType])(gKeepTask, 'R3k1');
    t0 = UpTime();
    while (!k->running && (us = RvElapsedUs(t0)) < kKpStartUs) {}
    LogF("cpu1: keeper %lu started at ctx %lu (\"cpu1 %lu\"; MPProcessors %lu, MPProcessorsScheduled %lu): an MP task "
         "of weight 1 (MPSetTaskWeight %ld; MPSetTaskType 'R3k1' %ld%s) in its registers, MPYield every %lu us; %s %lu us",
         (unsigned long)gKeepN, (unsigned long)c->id, (unsigned long)gPrefCpu1, (unsigned long)n, (unsigned long)sched,
         (long)we, (long)te, gKp.sym[kKpType] ? "" : ", not in this library", (unsigned long)kKpYieldUs,
         k->running ? "running after" : "NOT YET RUNNING after", (unsigned long)us);
}

/* the last context's deletion, or the process's end: the flag, then the task's end, waited for */
static void KeepStop(const char *why)
{
    RvKeep *k = gKeep;
    MPTaskInfo ti;
    OSStatus ie = -1, xe = 0, de = 0;
    AbsoluteTime t0;
    UInt32 us = 0;
    int how = 0;                        /* 1: it ended by itself; 2: MPTerminateTask ended it; 0: no end seen */
    double life, gap, cpu = -1.0;
    char ran[16], cpuPct[16], passes[24], endHow[96];
    if (!gKeepTask || !k) return;
    memset(&ti, 0, sizeof(ti));
    ti.version = kMPTaskInfoVersion;
    if (gKp.sym[kKpInfo]) ie = ((KpInfoFn)gKp.sym[kKpInfo])(gKeepTask, kMPTaskStateTaskInfo, &ti);
    k->stop = 1;
    __asm__ volatile("sync" : : : "memory");
    t0 = UpTime();
    for (;;) {
        if (((KpWaitFn)gKp.sym[kKpWait])(gKeepQ, NULL, NULL, NULL, kDurationImmediate) == noErr) { how = 1; break; }
        if ((us = RvElapsedUs(t0)) >= kKpStopUs) break;
    }
    if (!how) {
        xe = ((KpTaskEndFn)gKp.sym[kKpTaskEnd])(gKeepTask, 0);
        t0 = UpTime();
        for (;;) {
            if (((KpWaitFn)gKp.sym[kKpWait])(gKeepQ, NULL, NULL, NULL, kDurationImmediate) == noErr) { how = 2; break; }
            if (RvElapsedUs(t0) >= kKpStopUs) break;
        }
    }
    if (how) de = ((KpQDelFn)gKp.sym[kKpQDel])(gKeepQ);    /* (a queue the task may still post to is kept) */
    life = KpUs(k->lifeHi, k->lifeLo);
    gap = KpUs(k->gapHi, k->gapLo);
    KpPct(ran, (int)sizeof(ran), life - gap, life);
    if (ie == noErr) {                  /* (a Duration: negative is microseconds, positive milliseconds; the routine
                                         * RvElapsedUs uses, so the engine imports nothing new from DriverServicesLib) */
        AbsoluteTime zero;
        Duration du;
        zero.hi = zero.lo = 0;
        du = AbsoluteDeltaToDuration(ti.cpuTime, zero);
        cpu = du < 0 ? -(double)du : (double)du * 1000.0;
    }
    KpPct(cpuPct, (int)sizeof(cpuPct), cpu, life);
    if (k->passesHi) (void)RvFmt(passes, (int)sizeof(passes), "%lu x 2^32 + %lu", (unsigned long)k->passesHi,
                                 (unsigned long)k->passesLo);
    else (void)RvFmt(passes, (int)sizeof(passes), "%lu", (unsigned long)k->passesLo);
    if (how == 1) (void)RvFmt(endHow, (int)sizeof(endHow), "it ended by itself within %lu us", (unsigned long)us);
    else if (how == 2) (void)RvFmt(endHow, (int)sizeof(endHow), "it did not end within %lu ms: MPTerminateTask (%ld) "
                                   "ended it", (unsigned long)(kKpStopUs / 1000), (long)xe);
    else (void)RvFmt(endHow, (int)sizeof(endHow), "NO END SEEN (MPTerminateTask %ld): the task may still run this "
                     "engine's code", (long)xe);
    LogF("cpu1: keeper %lu stopped (%s) after %lu ms: %s passes, running %s of that (%lu gaps of %lu us or more, %lu ms "
         "in all), %lu yields; the MP library (MPExtractTaskState %ld): CPU time %lu ms (%s), %lu preemptions, last CPU "
         "%u; %s; the task's flag %lu%s", (unsigned long)gKeepN, why, (unsigned long)(long)(life / 1000.0), passes, ran,
         (unsigned long)k->gaps, (unsigned long)kKpGapUs, (unsigned long)(long)(gap / 1000.0), (unsigned long)k->yields,
         (long)ie, (unsigned long)(long)(cpu > 0.0 ? cpu / 1000.0 : 0.0), ie == noErr ? cpuPct : "not read",
         (unsigned long)ti.preemptions, (unsigned)ti.lastCPU, endHow, (unsigned long)k->running,
         de ? "; MPDeleteQueue failed" : "");
    if (how) {
        gKeepTask = NULL;
        gKeepQ = NULL;
        gKeep = NULL;
    }
}
