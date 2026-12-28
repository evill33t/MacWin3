// Unit tests: protected-mode rules, host interface and other behaviour the reference machine does not
// model. Included by cpu_test.cpp inside its anonymous namespace.

struct Outcome {
    int vector = -1;          // TestEnd / fault vector, -1 when step() ran out, -2 host-return trap
    GuestFault fault;
};
struct Vm {
    Cpu c;
    Vm() {
        c.loadSeg(S_SS, selOf(kStack16));
        c.loadSeg(S_DS, selOf(kData));
        c.loadSeg(S_ES, selOf(kExtra));
        c.gpr[R_SP] = 0x800;
        c.setFlags(0x3202);
    }
    void put(u32 at, std::initializer_list<int> bytes) { for (int b : bytes) code()[at++] = u8(b); }
    Outcome go(u32 at, std::initializer_list<int> bytes, u64 steps = 100000, int cs = kCode16) {
        put(at, bytes);
        code()[at + bytes.size()] = 0xCD;
        code()[at + bytes.size() + 1] = kEndInt;
        c.loadSeg(S_CS, selOf(cs));
        c.eip = at;
        Outcome o;
        try { if (!c.step(steps)) o.vector = -2; }
        catch (const TestEnd& e) { o.vector = e.vector; }
        catch (const GuestFault& f) { o.vector = vectorOf(f.kind); o.fault = f; }
        std::memset(code() + at, 0xCC, bytes.size() + 2);
        return o;
    }
};
// Runs a snippet that must fault at offset `ip` relative to its start.
void expectFault(const char* name, Vm& v, std::initializer_list<int> bytes, int vector, u32 ip = 0) {
    std::vector<u32> before(v.c.gpr, v.c.gpr + 8);
    Outcome o = v.go(0x400, bytes);
    CHECK(o.vector == vector, "%s: vector %d instead of %d", name, o.vector, vector);
    CHECK(v.c.eip == 0x400 + ip, "%s: ip %X", name, v.c.eip);
    if (ip == 0) CHECK(std::equal(before.begin(), before.end(), v.c.gpr), "%s: registers changed", name);
}

void testProtection() {
    using namespace mem;
    {
        Vm v;                                                  // null selectors load, but do not dereference
        v.c.ax(0);
        Outcome o = v.go(0x400, {0x8E, 0xD8, 0x8E, 0xC0});     // mov ds,ax / mov es,ax
        CHECK(o.vector == kEndInt && v.c.ds() == 0 && v.c.es() == 0);
        v.c.bx(0x10);
        expectFault("null ds read", v, {0x8B, 0x07}, 13);
        expectFault("null es write", v, {0x26, 0x88, 0x07}, 13);
        v.c.di(0);
        expectFault("null es stosb", v, {0xAA}, 13);
        v.c.bx(0);
        expectFault("null ds offset 0", v, {0x8A, 0x07}, 13);
        CHECK(v.go(0x400, {0x1E, 0x07}).vector == kEndInt, "push null / pop es");
    }
    {
        Vm v;                                                  // limits
        v.c.bx(0xFFF);
        CHECK(v.go(0x400, {0x8A, 0x07}).vector == kEndInt, "last byte is readable");
        expectFault("word across the limit", v, {0x8B, 0x07}, 13);
        expectFault("write across the limit", v, {0x89, 0x07}, 13);
        expectFault("rmw across the limit", v, {0x01, 0x07}, 13);
        v.c.bx(0xFFE);
        CHECK(v.go(0x400, {0x8B, 0x07}).vector == kEndInt);
        expectFault("les across the limit", v, {0xC4, 0x07}, 13);
        expectFault("fld m80", v, {0xDB, 0x2F}, 13);
        CHECK(v.c.fpu->isEmpty(0), "faulting load does not push");
        v.c.gpr[R_BX] = 0xFFFFFFFF;
        expectFault("offset arithmetic does not wrap past 4G", v, {0x67, 0x8B, 0x03}, 13);
        expectFault("fault after another instruction", v, {0x90, 0x67, 0x8B, 0x03}, 13, 1);
        Outcome o = v.go(0x400, {0xA1, 0xFF, 0x0F});
        CHECK(o.fault.sel == selOf(kData) && o.fault.off == 0xFFF && !o.fault.what.empty());
    }
    {
        Vm v;                                                  // access rights
        expectFault("write to code", v, {0x2E, 0xA3, 0x00, 0x10}, 13);
        CHECK(v.go(0x400, {0x2E, 0xA1, 0x00, 0x10}).vector == kEndInt, "code is readable");
        v.c.loadSeg(S_DS, selOf(kReadOnly));
        CHECK(v.go(0x400, {0xA1, 0x00, 0x01}).vector == kEndInt);
        expectFault("write to read-only", v, {0xA3, 0x00, 0x01}, 13);
        expectFault("inc read-only", v, {0xFF, 0x06, 0x00, 0x01}, 13);
        CHECK(v.go(0x400, {0x80, 0x3E, 0x00, 0x01, 0x05}).vector == kEndInt, "cmp only reads");
        v.c.ax(selOf(kReadOnly));
        expectFault("read-only ss", v, {0x8E, 0xD0}, 13);
        v.c.ax(selOf(kFree));
        expectFault("free selector", v, {0x8E, 0xD8}, 13);
        v.c.ax(selOf(kNpData));
        expectFault("not present ds", v, {0x8E, 0xD8}, 11);
        expectFault("not present ss", v, {0x8E, 0xD0}, 12);
        v.c.ax(0);
        expectFault("null ss", v, {0x8E, 0xD0}, 13);
        expectFault("call into data", v, {0x9A, 0, 0, selOf(kData) & 0xFF, selOf(kData) >> 8}, 13);
        expectFault("call to not present code", v, {0x9A, 0, 0, selOf(kNpCode) & 0xFF, selOf(kNpCode) >> 8}, 11);
        expectFault("jump to null", v, {0xEA, 0, 0, 0, 0}, 13);
    }
    {
        Vm v;                                                  // Windows: selectors are freed while still loaded
        u16 s = allocSelectors(1);
        setDescriptor(s, g_dataBase, 0xFF, kPresent | kWritable);
        v.c.loadSeg(S_ES, s);
        freeSelectors(s, 1);
        v.c.refreshSegs();
        CHECK(v.c.es() == s && v.c.seg[S_ES].flags == 0 && v.c.seg[S_ES].limit == 0);
        CHECK(v.go(0x400, {0x06, 0x58}).vector == kEndInt && v.c.ax() == s, "es still reads back");
        expectFault("use of a freed selector", v, {0x26, 0xA0, 0, 0}, 13);
        expectFault("pop of a freed selector", v, {0x06, 0x07}, 13, 1);
        setDescriptor(s, g_dataBase, 0xFF, kPresent | kWritable);
        v.c.refreshSegs();
        CHECK(v.go(0x400, {0x26, 0xA0, 0, 0}).vector == kEndInt, "cache returns with the descriptor");
        // A flat 4 GB selector must not reach beyond the arena.
        setDescriptor(s, 0, 0xFFFFFFFF, kPresent | kWritable);
        v.c.loadSeg(S_ES, s);
        v.c.gpr[R_BX] = 0xF0000000;
        expectFault("flat selector beyond the arena", v, {0x26, 0x67, 0x8B, 0x03}, 13);
        freeSelectors(s, 1);
    }
    {
        Vm v;                                                  // stack
        v.c.sp(0);
        expectFault("push below a 4K stack", v, {0x50}, 12);   // SP wraps to FFFE, above the limit
        v.c.sp(0xFFF);
        expectFault("pop across the limit", v, {0x58}, 12);
        expectFault("ret across the limit", v, {0xC3}, 12);
        v.c.sp(0x1000);
        CHECK(v.go(0x400, {0x50}).vector == kEndInt && v.c.sp() == 0xFFE);
        v.c.sp(4);
        expectFault("pusha without room", v, {0x60}, 12);
        expectFault("enter without room", v, {0xC8, 0, 0, 5}, 12);
        v.c.bp(0x2000);
        expectFault("bp based access", v, {0x8B, 0x46, 0}, 12);
        v.c.sp(0x100);
        v.c.bx(0x1000);
        expectFault("pop into bad memory keeps sp", v, {0x8F, 0x07}, 13);
        u16 s = allocSelectors(1);                             // 64K stack: SP wraps
        u32 base = linearAlloc(0x10000);
        setDescriptor(s, base, 0xFFFF, kPresent | kWritable);
        v.c.loadSeg(S_SS, s);
        v.c.gpr[R_SP] = 0xABCD0000;
        v.c.ax(0x1234);
        CHECK(v.go(0x400, {0x50}).vector == kEndInt && v.c.gpr[R_SP] == 0xABCDFFFE && rd16(FarPtr(s, 0xFFFE)) == 0x1234);
        CHECK(v.go(0x400, {0x5B}).vector == kEndInt && v.c.gpr[R_SP] == 0xABCD0000 && v.c.bx() == 0x1234);
        v.c.sp(1);
        expectFault("push at sp=1", v, {0x50}, 12);
        CHECK(v.c.sp() == 1);
        freeSelectors(s, 1);
        linearFree(base);
    }
    {
        Vm v;                                                  // string faults leave a restartable state
        v.c.si(0x100); v.c.di(0xFF0); v.c.cx(0x20);
        Outcome o = v.go(0x400, {0xF3, 0xA4});
        CHECK(o.vector == 13 && v.c.eip == 0x400 && v.c.cx() == 0x10 && v.c.di() == 0x1000 && v.c.si() == 0x110, "cx=%X di=%X", v.c.cx(), v.c.di());
        CHECK(std::memcmp(data(0x100), data(0x1FF0), 16) == 0);
        v.c.di(0xFFC); v.c.cx(4); v.c.gpr[R_AX] = 0x11223344;
        o = v.go(0x400, {0xF3, 0x66, 0xAB});
        CHECK(o.vector == 13 && v.c.cx() == 3 && v.c.di() == 0x1000);
        v.c.di(0xFF0); v.c.cx(0xFFFF); v.c.ax(0x55AA);
        std::memset(data(0x1FF0), 0, 16);
        o = v.go(0x400, {0xF2, 0xAE});                         // scan runs into the limit
        CHECK(o.vector == 13 && v.c.di() == 0x1000 && v.c.cx() == 0xFFEF);
        data(0x1FF8)[0] = 0xAA;
        v.c.di(0xFF0); v.c.cx(0xFFFF);
        o = v.go(0x400, {0xF2, 0xAE});
        CHECK(o.vector == kEndInt && v.c.di() == 0xFF9 && v.c.cx() == 0xFFF6 && (v.c.flags() & 0x40));
        v.c.di(0x1000); v.c.cx(0);
        CHECK(v.go(0x400, {0xF3, 0xAA}).vector == kEndInt, "count zero touches nothing");
        v.c.loadSeg(S_ES, selOf(kReadOnly));
        v.c.di(0); v.c.cx(5);
        o = v.go(0x400, {0xF3, 0xAA});
        CHECK(o.vector == 13 && v.c.cx() == 5);
        // 64K wrap of SI while counting down
        u32 base = linearAlloc(0x10000);
        u16 s = allocSelectors(1);
        setDescriptor(s, base, 0xFFFF, kPresent | kWritable);
        v.c.loadSeg(S_ES, s);
        v.c.di(0xFFFE); v.c.cx(4); v.c.al(0x77);
        o = v.go(0x400, {0xF3, 0xAA});
        CHECK(o.vector == kEndInt && v.c.di() == 2 && g_arena[base] == 0x77 && g_arena[base + 1] == 0x77 && g_arena[base + 0xFFFF] == 0x77 && !g_arena[base + 2]);
        freeSelectors(s, 1);
        linearFree(base);
    }
}

void testCodeSegment() {
    using namespace mem;
    Vm v;
    u32 base = linearAlloc(0x100);
    u16 s = allocSelectors(1);
    u8* p = g_arena + base;
    setDescriptor(s, base, 0x1F, kPresent | kCode);
    auto run = [&](u32 ip) {
        v.c.loadSeg(S_CS, s);
        v.c.eip = ip;
        Outcome o;
        try { if (!v.c.step(100)) o.vector = -2; }
        catch (const TestEnd& e) { o.vector = e.vector; }
        catch (const GuestFault& f) { o.vector = vectorOf(f.kind); o.fault = f; }
        return o;
    };
    std::memset(p, 0x40, 0x20);                                // inc ax up to the very end
    v.c.ax(0);
    Outcome o = run(0);
    CHECK(o.vector == 13 && v.c.eip == 0x20 && v.c.ax() == 0x20, "ran to %X, ax=%X", v.c.eip, v.c.ax());
    p[0x1E] = 0xCD; p[0x1F] = kEndInt;                         // an instruction that just fits
    v.c.ax(0);
    CHECK(run(0).vector == kEndInt && v.c.ax() == 0x1E);
    p[0x1F] = 0xB8;                                            // mov ax,imm16 cut off by the limit
    p[0x1E] = 0x90;
    CHECK(run(0x1E).vector == 13 && v.c.eip == 0x1F);
    p[0x10] = 0xEB; p[0x11] = 0x40;                            // jump out of the segment: reported at the jump
    CHECK(run(0x10).vector == 13 && v.c.eip == 0x10, "ip=%X", v.c.eip);
    p[0x10] = 0xE8; p[0x11] = 0x40; p[0x12] = 0;
    v.c.sp(0x800);
    CHECK(run(0x10).vector == 13 && v.c.eip == 0x10 && v.c.sp() == 0x800);
    p[0x1A] = 0x75; p[0x1B] = 0xFD;                            // loop in the tail zone: dec cx / jnz
    p[0x19] = 0x49; p[0x1C] = 0xCD; p[0x1D] = kEndInt;
    v.c.cx(20);
    CHECK(run(0x19).vector == kEndInt && v.c.cx() == 0);
    freeSelectors(s, 1);
    linearFree(base);

    std::memset(code() + 0x500, 0x66, 20);                     // endless prefixes
    CHECK(v.go(0x520 - 0x20, {0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x90}).vector == 13);
    std::memset(code() + 0x500, 0xCC, 32);
    CHECK(v.go(0x400, {0xF1, 1, 0}).vector == 6 && v.c.eip == 0x400, "host call opcode outside the host segment");
    CHECK(v.go(0x400, {0x0F, 0x0B}).vector == 6 && v.c.eip == 0x400);
    CHECK(v.go(0x400, {0xD9, 0x08}).vector == 6, "reserved escape");
    // IP wraps at 64K for jumps
    code()[0xFFFE] = 0xEB; code()[0xFFFF] = 0x02;
    v.c.loadSeg(S_CS, selOf(kCode16));
    code()[2] = 0xCD; code()[3] = kEndInt;
    v.c.eip = 0xFFFE;
    int vec = 0;
    try { v.c.step(5); } catch (const TestEnd& e) { vec = e.vector; } catch (const GuestFault&) { vec = -9; }
    CHECK(vec == kEndInt && v.c.eip == 4);
    code()[0xFFFE] = code()[0xFFFF] = code()[2] = code()[3] = 0xCC;
}

void testFlags() {
    Vm v;
    // ZF and SF both set exists only through POPF/SAHF/IRET and must survive until the next ALU result.
    for (int f = 0; f < 256; f++) {
        u32 want = (u32(f) & 0xD5) | 2;
        v.c.ax(u16(f << 8));
        v.go(0x400, {0x9E, 0x9F});
        CHECK(v.c.ah() == want, "sahf/lahf %02X -> %02X", f, v.c.ah());
        v.go(0x400, {0x0F, 0x94, 0xC0, 0x0F, 0x98, 0xC3, 0x0F, 0x9A, 0xC1, 0x0F, 0x92, 0xC2});  // setz setns? sets setp setc
        CHECK(v.c.al() == (f >> 6 & 1) && v.c.bl() == (f >> 7) && v.c.cl() == (f >> 2 & 1) && v.c.dl() == (f & 1), "f=%02X", f);
    }
    v.c.setFlags(0x0EC7 | 0x4000);
    CHECK((v.c.flags() & 0x7FFF) == 0x4EC7, "%X", v.c.flags());
    v.c.setFlags(0x0202);
    v.go(0x400, {0x68, 0xFF, 0xFE, 0x9D});                     // popf cannot change IOPL
    CHECK((v.c.flags() & 0xF000) == 0x4000);
    v.go(0x400, {0xFA});
    CHECK(!v.c.iflag);
    v.go(0x400, {0xFB});
    CHECK(v.c.iflag);
    v.c.ax(0xFB);
    v.go(0x400, {0xD4, 0xEA});                                 // AAM with a base above 127
    CHECK(v.c.ax() == 0x0111, "%X", v.c.ax());
    v.go(0x400, {0xD5, 0xEA});
    CHECK(v.c.ax() == u8(0x11 + 0xEA), "%X", v.c.ax());
    // Single stepping: one INT 1 per instruction after the POPF.
    static int traps;
    traps = 0;
    setIntHandler(1, [](Cpu&) { traps++; return true; });
    v.c.setFlags(0x0302);
    v.go(0x400, {0x90, 0x90, 0x68, 0x02, 0x02, 0x9D, 0x90});
    CHECK(traps == 4, "%d traps", traps);
    CHECK(!v.c.tf);
    setIntHandler(1, [](Cpu&) -> bool { throw TestEnd{1}; });
}

void testHostInterface() {
    using namespace mem;
    Vm v;
    static int calls;
    calls = 0;
    FarPtr fn = api::addHostEntry([](Cpu& c) {
        calls++;
        CHECK(c.icount > 0 || calls == 1);
        c.ax(u16(c.ax() + 1));
        api::farReturn(c, 2);
    }, "test");
    v.c.ax(5);
    Outcome o = v.go(0x400, {0x50, 0x9A, fn.off() & 0xFF, fn.off() >> 8, fn.sel() & 0xFF, fn.sel() >> 8, 0x40});
    CHECK(o.vector == kEndInt && calls == 1 && v.c.ax() == 7 && v.c.sp() == 0x800 && v.c.cs() == selOf(kCode16));

    // The return trap ends run(); CS:IP stay on it.
    FarPtr trap = api::returnTrap();
    v.c.push16(trap.sel());
    v.c.push16(trap.off());
    o = v.go(0x400, {0xB8, 0x34, 0x12, 0xCB});
    CHECK(o.vector == -2 && v.c.ax() == 0x1234 && v.c.sp() == 0x800 && v.c.cs() == trap.sel() && v.c.eip == trap.off());
    v.c.run();                                                 // still on the trap: returns at once
    CHECK(v.c.eip == trap.off());

    // Faults of a native handler keep the host CS:IP; handler-changed descriptors take effect.
    FarPtr bad = api::addHostEntry([](Cpu&) { mem::fault(0x1234, 0x56, "from native code"); }, "bad");
    o = v.go(0x400, {0x9A, bad.off() & 0xFF, bad.off() >> 8, bad.sel() & 0xFF, bad.sel() >> 8});
    CHECK(o.vector == 13 && o.fault.sel == 0x1234 && v.c.cs() == bad.sel() && v.c.eip == u32(bad.off() + 3));
    v.c.sp(0x800);

    // INT n sees IP behind the instruction and may redirect it.
    static u32 seenIp;
    setIntHandler(0x21, [](Cpu& c) { seenIp = c.eip; c.eip += 1; c.cf = true; return true; });
    v.c.ax(0);
    o = v.go(0x400, {0xF8, 0xCD, 0x21, 0x40, 0x40});
    CHECK(o.vector == kEndInt && seenIp == 0x403 && v.c.ax() == 1);
    setIntHandler(0x21, [](Cpu& c) { c.loadSeg(S_CS, selOf(kCode32)); c.eip = 0x500; return true; });
    v.put(0x500, {0xB8, 0x78, 0x56, 0x34, 0x12, 0xCD, kEndInt});  // decoded with 32-bit defaults
    o = v.go(0x400, {0xCD, 0x21});
    CHECK(o.vector == kEndInt && v.c.gpr[R_AX] == 0x12345678 && v.c.eip == 0x507);
    std::memset(code() + 0x500, 0xCC, 16);

    // step() executes exactly n instructions, prefixes and REP included.
    v.c.ax(0);
    v.c.cx(10); v.c.di(0);
    o = v.go(0x400, {0x40, 0xF3, 0xAA, 0x40, 0x40, 0x40}, 3);
    CHECK(o.vector == -1 && v.c.ax() == 2 && v.c.eip == 0x404);
    u64 before = v.c.icount;
    o = v.go(0x400, {0xB9, 0x10, 0x27, 0x49, 0x75, 0xFD}, 20001);
    CHECK(o.vector == -1 && v.c.icount - before == 20001 && v.c.cx() == 0 && v.c.eip == 0x406);

    // Divide errors can be redirected into the program's own handler.
    g_cpuFaultHook = [](Cpu& c, const GuestFault& f) {
        if (f.kind != GuestFault::DivideByZero) return false;
        c.bx(u16(c.eip));
        c.eip += 2;
        return true;
    };
    v.c.cx(0); v.c.ax(3);
    o = v.go(0x400, {0xF7, 0xF1, 0x40});
    CHECK(o.vector == kEndInt && v.c.bx() == 0x400 && v.c.ax() == 4);
    CHECK(v.go(0x400, {0x0F, 0x0B}).vector == 6, "hook declines");
    g_cpuFaultHook = nullptr;
    expectFault("divide error", v, {0xF7, 0xF1}, 0);
}

void testTasks() {
    // Nested guest calls through native code, and termination of an endless loop from another thread.
    static u32 result;
    static std::atomic<bool> finished;
    static u16 exitCode;
    result = 0;
    finished = false;
    static FarPtr back = api::addHostEntry([](Cpu& c) {
        u16 n = api::stackArg<u16>(c, 0);
        u32 r = n ? api::callFar(FarPtr(selOf(kCode16), 0x600), api::Args().w(u16(n - 1))) : 100;
        c.ax(u16(r + n));
        api::farReturn(c, 2);
    }, "nest");
    // f(n): push bp / mov bp,sp / push [bp+6] / call far back / pop bp / retf 2
    Vm v;
    v.put(0x600, {0x55, 0x8B, 0xEC, 0xFF, 0x76, 0x06, 0x9A, back.off() & 0xFF, back.off() >> 8, back.sel() & 0xFF, back.sel() >> 8, 0x5D, 0xCA, 2, 0});
    Task* t = sched::create([](Task& t) {
        t.cpu.loadSeg(S_SS, selOf(kStack16));
        t.cpu.loadSeg(S_DS, selOf(kData));
        t.cpu.gpr[R_SP] = 0xF00;
        t.cpu.loadSeg(S_CS, selOf(kCode16));
        result = api::callFar(FarPtr(selOf(kCode16), 0x600), api::Args().w(20));
        code()[0x700] = 0xEB; code()[0x701] = 0xFE;            // jmp $
        t.exitCode = 77;
        finished = true;
        api::callFar(FarPtr(selOf(kCode16), 0x700), api::Args());
    });
    sched::onTaskExit([](Task& t) { exitCode = t.exitCode; });
    while (!finished) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    auto t0 = std::chrono::steady_clock::now();
    sched::terminate(t);
    sched::waitAll();
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK((result & 0xFFFF) == 100 + 210, "nested result %X", result);
    CHECK(exitCode == 77);
    CHECK(ms < 200, "termination took %.1f ms", ms);
    std::memset(code() + 0x600, 0xCC, 0x110);
}

void testPorts() {
    Vm v;
    // wait for retrace to start and end, as every VGA polling loop does
    Outcome o = v.go(0x400, {0xBA, 0xDA, 0x03, 0xEC, 0xA8, 0x08, 0x74, 0xFB, 0xEC, 0xA8, 0x08, 0x75, 0xFB}, 1000);
    CHECK(o.vector == kEndInt, "3DAh polling");
    o = v.go(0x400, {0xE4, 0x61, 0x24, 0x10, 0x8A, 0xE0, 0xE4, 0x61, 0x24, 0x10, 0x3A, 0xC4, 0x74, 0xF8}, 100000000);
    CHECK(o.vector == kEndInt, "refresh toggle");
    // latch and read timer 0 twice: it counts down
    auto timer = [&] {
        v.go(0x400, {0xB0, 0x00, 0xE6, 0x43, 0xE4, 0x40, 0x8A, 0xE0, 0xE4, 0x40, 0x86, 0xE0});
        return v.c.ax();
    };
    u16 a = timer();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    u16 d = u16(a - timer());
    CHECK(d > 11000 && d < 40000, "timer advanced by %u ticks in 10 ms", d);
    v.go(0x400, {0xBA, 0xF8, 0x03, 0xEC});
    CHECK(v.c.al() == 0xFF, "no UART");
    v.go(0x400, {0xB0, 0x0D, 0xE6, 0x70, 0xE4, 0x71});
    CHECK(v.c.al() == 0x80, "CMOS battery");
    CHECK(v.go(0x400, {0xF4}).vector == kEndInt, "hlt");
    v.c.bx(0x100);
    CHECK(v.go(0x400, {0x0F, 0x01, 0xE0, 0x0F, 0x01, 0x07, 0x0F, 0x01, 0x0F, 0x0F, 0x00, 0xC1}).vector == kEndInt && (v.c.ax() & 1), "smsw/sgdt/sidt/sldt");
    CHECK(v.go(0x400, {0x0F, 0x01, 0x17}).vector == 13, "lgdt is privileged");
    CHECK(v.go(0x400, {0x0F, 0x06}).vector == 13, "clts is privileged");
}

struct FpuVector { u16 op, rc, cc; F80 st0, st1, want; };
const FpuVector kFpuVectors[] = {
#include "fpu_vectors.inc"
};

void testFpu() {
    for (const FpuVector& t : kFpuVectors) {
        Vm v;
        Fpu& f = *v.c.fpu;
        f.setControl(u16(0x037F | t.rc << 10));
        f.push(t.st1);
        f.push(t.st0);
        Outcome o = v.go(0x400, {0xD8 | t.op >> 8, t.op & 0xFF});
        int at = t.op == 0x1F2 ? 1 : 0;                        // FPTAN pushes 1.0 on top
        F80 r = f.st(at);
        CHECK(o.vector == kEndInt && r == t.want, "op %03X rc %d x=%04X:%016llX y=%04X:%016llX got %04X:%016llX want %04X:%016llX", t.op, t.rc,
              t.st0.se, (unsigned long long)t.st0.m, t.st1.se, (unsigned long long)t.st1.m, r.se, (unsigned long long)r.m, t.want.se, (unsigned long long)t.want.m);
        if (t.op == 0x1F5 || t.op == 0x1F8) CHECK((f.sw & (Fpu::C0 | Fpu::C1 | Fpu::C2 | Fpu::C3)) == t.cc, "op %03X cc %X want %X", t.op, f.sw, t.cc);
        else CHECK(f.sw & Fpu::PE);
    }
    Vm v;
    Fpu& f = *v.c.fpu;
    v.c.bx(0x100);
    f.setControl(0x0B7F);
    f.push(F80{0x77FC380C0DE534F2, 0});                        // fyl2x with a denormal factor
    f.push(F80{0xAE3C8DCAC2841191, 0x3FFB});
    v.go(0x400, {0xD9, 0xF1});
    CHECK(f.st() == F80({0xD547901C0F839EBA, 0x8002}));
    for (s64 x : {s64(0), s64(1), s64(-1), INT64_MAX, INT64_MIN, s64(0x123456789ABCDEF1), s64(-999999999999999999)}) {
        f.reset();
        f.setControl(0x007F);                                  // 24-bit precision must not touch loads and stores
        std::memcpy(data(0x100), &x, 8);
        v.go(0x400, {0xDF, 0x2F, 0xDF, 0x7F, 0x10});           // fild qword / fistp qword
        s64 y;
        std::memcpy(&y, data(0x110), 8);
        CHECK(x == y && !(f.sw & 0xFF) && f.isEmpty(), "fild/fistp %llX -> %llX", (long long)x, (long long)y);
    }
    f.reset();
    f.setControl(0x007F);
    u8 bcd[10] = {0x21, 0x43, 0x65, 0x87, 0x09, 0x21, 0x43, 0x65, 0x97, 0x80};
    std::memcpy(data(0x100), bcd, 10);
    v.go(0x400, {0xDF, 0x27, 0xDF, 0x77, 0x10});               // fbld / fbstp
    CHECK(!std::memcmp(data(0x110), bcd, 10) && f.isEmpty());

    f.reset();                                                 // stack faults
    v.go(0x400, {0xD8, 0xC1});
    CHECK((f.sw & (Fpu::IE | Fpu::SF | Fpu::C1)) == (Fpu::IE | Fpu::SF) && f.st() == F80({0xC000000000000000, 0xFFFF}), "underflow");
    f.reset();
    for (int i = 0; i < 8; i++) f.push(double(i));
    CHECK(!(f.sw & Fpu::IE));
    v.go(0x400, {0xD9, 0xE8});
    CHECK((f.sw & (Fpu::IE | Fpu::SF | Fpu::C1)) == (Fpu::IE | Fpu::SF | Fpu::C1) && f.st() == F80({0xC000000000000000, 0xFFFF}), "overflow");

    f.reset();                                                 // environment layouts
    f.push(3.0);
    v.c.bx(0x100);
    double two = 2;
    std::memcpy(data(0x120), &two, 8);
    v.go(0x400, {0xDC, 0x4F, 0x20, 0xD9, 0x37});               // fmul qword [bx+20h] / fnstenv [bx]
    u16 env[7];
    std::memcpy(env, data(0x100), 14);
    CHECK(env[0] == 0x037F && env[1] >> 11 == 7 && env[2] == 0x3FFF && env[3] == 0x400 && env[4] == selOf(kCode16) && env[5] == 0x120 && env[6] == selOf(kData), "env %X %X %X %X %X", env[1], env[2], env[3], env[5], env[6]);
    f.push(-2.5);
    F80 a = f.st(0), b = f.st(1);
    v.go(0x400, {0xDD, 0x37});                                 // fnsave
    CHECK(f.isEmpty() && f.cw == 0x037F && f.top == 0);
    v.go(0x400, {0x9B, 0xDD, 0x27});                           // frstor
    CHECK(f.st(0) == a && f.st(1) == b && f.isEmpty(2) && f.top == 6);
    v.go(0x400, {0x66, 0xDD, 0x37, 0x66, 0xDD, 0x27, 0xDF, 0xE0});
    CHECK(f.st(0) == a && f.st(1) == b && v.c.ax() == 6 << 11, "32-bit image, fnstsw %X", v.c.ax());

    // Unmasked exception: INT 75h before the next waiting instruction, exactly once.
    static int irqs;
    static u32 irqIp;
    irqs = 0;
    setIntHandler(0x75, [](Cpu& c) { irqs++; irqIp = c.eip; return true; });
    f.reset();
    f.setControl(0x037B);                                      // ZE unmasked
    v.go(0x400, {0xD9, 0xE8, 0xD9, 0xEE, 0xDE, 0xF9, 0xDF, 0xE0, 0x9B, 0x90, 0x9B, 0xD9, 0xE8});
    CHECK(irqs == 1 && irqIp == 0x408 && (v.c.ax() & (Fpu::ZE | Fpu::ES)) == (Fpu::ZE | Fpu::ES), "irqs=%d ip=%X sw=%X", irqs, irqIp, v.c.ax());
    f.reset();
    f.setControl(0x037B);
    irqs = 0;
    v.go(0x400, {0xD9, 0xE8, 0xD9, 0xEE, 0xDE, 0xF9, 0xDB, 0xE2, 0x9B});  // FNCLEX withdraws the request
    CHECK(irqs == 0);

    CHECK(F80::fromDouble(0.1).toDouble() == 0.1 && F80::fromInt(-7).toDouble() == -7);
    // C run-time pow(10, 2): fyl2x, split, f2xm1, fscale
    f.reset();
    f.push(2.0);
    f.push(10.0);
    v.go(0x400, {0xD9, 0xF1, 0xD9, 0xC0, 0xD9, 0xFC, 0xDC, 0xE9, 0xD9, 0xC9, 0xD9, 0xF0, 0xD9, 0xE8, 0xDE, 0xC1, 0xD9, 0xFD});
    CHECK(f.st().toDouble() == 100.0, "pow(10,2) = %.17g", f.st().toDouble());
}

void testDisassembler() {
    struct T { std::initializer_list<int> b; const char* text; };
    const T tests[] = {
        {{0x55}, "push bp"}, {{0x8B, 0xEC}, "mov bp,sp"}, {{0x8E, 0xD8}, "mov ds,ax"},
        {{0x26, 0x8B, 0x47, 0x04}, "mov ax,es:[bx+4h]"}, {{0xC7, 0x46, 0xFE, 0x00, 0x00}, "mov word [bp-2h],0000h"},
        {{0x9A, 0x34, 0x12, 0x78, 0x56}, "call 5678h:1234h"}, {{0x74, 0x02}, "je 0104h"}, {{0xF3, 0xA4}, "rep movsb"},
        {{0x66, 0xC1, 0xE0, 0x10}, "shl eax,10h"}, {{0x0F, 0xB6, 0x07}, "movzx ax,byte [bx]"}, {{0xDD, 0x5E, 0xF8}, "fstp qword [bp-8h]"},
        {{0xDE, 0xC9}, "fmulp st(1),st"}, {{0xCD, 0x21}, "int 21h"}, {{0xC8, 0x10, 0x00, 0x00}, "enter 0010h,00h"},
        {{0xF6, 0x46, 0x06, 0x01}, "test byte [bp+6h],01h"}, {{0xFF, 0x5E, 0xFC}, "call far [bp-4h]"}, {{0x0F, 0xFF}, "db 0Fh"},
    };
    for (const T& t : tests) {
        int i = 0, n = 0;
        for (int b : t.b) code()[0x100 + i++] = u8(b);
        std::string s = disassemble(FarPtr(selOf(kCode16), 0x100), &n);
        CHECK(s == t.text && (n == i || s.substr(0, 2) == "db"), "'%s' (%d) instead of '%s'", s.c_str(), n, t.text);
        std::memset(code() + 0x100, 0xCC, 16);
    }
    int n = -1;
    CHECK(disassemble(FarPtr(0, 0), &n) == "??" && n == 0);
    // Decoder and interpreter must agree on instruction lengths.
    Cpu c;
    int compared = 0;
    for (const Case& k : generate(77, 20000)) {
        std::string s;
        int len = disassembleBytes(k.code, 32, k.eip, k.cs == selOf(kCode32), &s);
        if (std::string(kForms[k.form].name) == "sequence" || s[0] == 'j' || s.find("call") != s.npos || s.find("ret") != s.npos || s.find("loop") != s.npos) continue;
        Result r = interpret(c, k);
        if (r.vector != kEndInt) continue;
        compared++;
        CHECK(r.eip == k.eip + u32(len) + 2, "length of '%s': %d, executed %d", s.c_str(), len, int(r.eip - k.eip) - 2);
    }
    CHECK(compared > 10000);
}

void unitTests() {
    testProtection();
    testCodeSegment();
    testFlags();
    testHostInterface();
    testPorts();
    testFpu();
    testDisassembler();
    testTasks();
}
