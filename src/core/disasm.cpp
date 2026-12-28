#include "core/disasm.h"

#include <cstdio>

#include "core/memory.h"

namespace {

// Operand codes in the tables: a letter for the kind and one for the size.
//   E ModRM operand   G register from ModRM   M memory only   R register from the rm field
//   S segment register   I immediate   J branch displacement   O direct offset   A far pointer
//   C/D/T control/debug/test register   X/Y string operands   Z register from the opcode's low bits
//   sizes: b byte, w word, d dword, v operand size, p far pointer, a BOUND pair, s 6 bytes,
//          n unsized; "Ib" after a word operand is sign-extended when written "Is"
// Names starting with '#' select from a group table by the ModRM reg field.
const char* const kMain[256] = {
    "add Eb,Gb", "add Ev,Gv", "add Gb,Eb", "add Gv,Ev", "add al,Ib", "add eAX,Iv", "push es", "pop es",
    "or Eb,Gb", "or Ev,Gv", "or Gb,Eb", "or Gv,Ev", "or al,Ib", "or eAX,Iv", "push cs", nullptr,
    "adc Eb,Gb", "adc Ev,Gv", "adc Gb,Eb", "adc Gv,Ev", "adc al,Ib", "adc eAX,Iv", "push ss", "pop ss",
    "sbb Eb,Gb", "sbb Ev,Gv", "sbb Gb,Eb", "sbb Gv,Ev", "sbb al,Ib", "sbb eAX,Iv", "push ds", "pop ds",
    "and Eb,Gb", "and Ev,Gv", "and Gb,Eb", "and Gv,Ev", "and al,Ib", "and eAX,Iv", nullptr, "daa",
    "sub Eb,Gb", "sub Ev,Gv", "sub Gb,Eb", "sub Gv,Ev", "sub al,Ib", "sub eAX,Iv", nullptr, "das",
    "xor Eb,Gb", "xor Ev,Gv", "xor Gb,Eb", "xor Gv,Ev", "xor al,Ib", "xor eAX,Iv", nullptr, "aaa",
    "cmp Eb,Gb", "cmp Ev,Gv", "cmp Gb,Eb", "cmp Gv,Ev", "cmp al,Ib", "cmp eAX,Iv", nullptr, "aas",
    "inc Zv", "inc Zv", "inc Zv", "inc Zv", "inc Zv", "inc Zv", "inc Zv", "inc Zv",
    "dec Zv", "dec Zv", "dec Zv", "dec Zv", "dec Zv", "dec Zv", "dec Zv", "dec Zv",
    "push Zv", "push Zv", "push Zv", "push Zv", "push Zv", "push Zv", "push Zv", "push Zv",
    "pop Zv", "pop Zv", "pop Zv", "pop Zv", "pop Zv", "pop Zv", "pop Zv", "pop Zv",
    "pusha@", "popa@", "bound Gv,Ma", "arpl Ew,Gw", nullptr, nullptr, nullptr, nullptr,
    "push Iv", "imul Gv,Ev,Iv", "push Is", "imul Gv,Ev,Is", "insb", "ins%", "outsb", "outs%",
    "jo Jb", "jno Jb", "jb Jb", "jae Jb", "je Jb", "jne Jb", "jbe Jb", "ja Jb",
    "js Jb", "jns Jb", "jpe Jb", "jpo Jb", "jl Jb", "jge Jb", "jle Jb", "jg Jb",
    "#0 Eb,Ib", "#0 Ev,Iv", "#0 Eb,Ib", "#0 Ev,Is", "test Eb,Gb", "test Ev,Gv", "xchg Eb,Gb", "xchg Ev,Gv",
    "mov Eb,Gb", "mov Ev,Gv", "mov Gb,Eb", "mov Gv,Ev", "mov Ew,Sw", "lea Gv,Mn", "mov Sw,Ew", "#1 Ev",
    "nop", "xchg Zv,eAX", "xchg Zv,eAX", "xchg Zv,eAX", "xchg Zv,eAX", "xchg Zv,eAX", "xchg Zv,eAX", "xchg Zv,eAX",
    "cbw~", "cwd~", "call Ap", "wait", "pushf@", "popf@", "sahf", "lahf",
    "mov al,Ob", "mov eAX,Ov", "mov Ob,al", "mov Ov,eAX", "movsb", "movs%", "cmpsb", "cmps%",
    "test al,Ib", "test eAX,Iv", "stosb", "stos%", "lodsb", "lods%", "scasb", "scas%",
    "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib", "mov Zb,Ib",
    "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv", "mov Zv,Iv",
    "#2 Eb,Ib", "#2 Ev,Ib", "ret Iw", "ret", "les Gv,Mp", "lds Gv,Mp", "#3 Eb,Ib", "#3 Ev,Iv",
    "enter Iw,Ib", "leave", "retf Iw", "retf", "int3", "int Ib", "into", "iret@",
    "#2 Eb,1", "#2 Ev,1", "#2 Eb,cl", "#2 Ev,cl", "aam Ib", "aad Ib", "salc", "xlatb",
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    "loopne Jb", "loope Jb", "loop Jb", "jcxz Jb", "in al,Ib", "in eAX,Ib", "out Ib,al", "out Ib,eAX",
    "call Jv", "jmp Jv", "jmp Ap", "jmp short Jb", "in al,dx", "in eAX,dx", "out dx,al", "out dx,eAX",
    nullptr, "hostcall Iw", nullptr, nullptr, "hlt", "cmc", "#4 Eb", "#4 Ev",
    "clc", "stc", "cli", "sti", "cld", "std", "#5 Eb", "#6 Ev",
};
const char* const kGroups[][8] = {
    {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"},                  // 0: 80-83
    {"pop", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},   // 1: 8F
    {"rol", "ror", "rcl", "rcr", "shl", "shr", "shl", "sar"},                 // 2: shifts
    {"mov", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},   // 3: C6/C7
    {"test", "test", "not", "neg", "mul", "imul", "div", "idiv"},             // 4: F6/F7 (test adds an immediate)
    {"inc", "dec", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},     // 5: FE
    {"inc", "dec", "call", "call far", "jmp", "jmp far", "push", nullptr},    // 6: FF
    {"sldt", "str", "lldt", "ltr", "verr", "verw", nullptr, nullptr},         // 7: 0F 00
    {"sgdt", "sidt", "lgdt", "lidt", "smsw", nullptr, "lmsw", "invlpg"},      // 8: 0F 01
    {nullptr, nullptr, nullptr, nullptr, "bt", "bts", "btr", "btc"},          // 9: 0F BA
};
const char* const kCond[16] = {"o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "pe", "po", "l", "ge", "le", "g"};

const char* table0F(u8 op, char (&buf)[16]) {
    if (op >= 0x80 && op <= 0x8F) { snprintf(buf, sizeof buf, "j%s Jv", kCond[op & 15]); return buf; }
    if (op >= 0x90 && op <= 0x9F) { snprintf(buf, sizeof buf, "set%s Eb", kCond[op & 15]); return buf; }
    if (op >= 0xC8 && op <= 0xCF) return "bswap Zd";
    switch (op) {
    case 0x00: return "#7 Ew";
    case 0x01: return "#8 En";
    case 0x02: return "lar Gv,Ew";
    case 0x03: return "lsl Gv,Ew";
    case 0x06: return "clts";
    case 0x08: return "invd";
    case 0x09: return "wbinvd";
    case 0x0B: return "ud2";
    case 0x20: return "mov Rd,Cd";
    case 0x21: return "mov Rd,Dd";
    case 0x22: return "mov Cd,Rd";
    case 0x23: return "mov Dd,Rd";
    case 0xA0: return "push fs";
    case 0xA1: return "pop fs";
    case 0xA3: return "bt Ev,Gv";
    case 0xA4: return "shld Ev,Gv,Ib";
    case 0xA5: return "shld Ev,Gv,cl";
    case 0xA8: return "push gs";
    case 0xA9: return "pop gs";
    case 0xAB: return "bts Ev,Gv";
    case 0xAC: return "shrd Ev,Gv,Ib";
    case 0xAD: return "shrd Ev,Gv,cl";
    case 0xAF: return "imul Gv,Ev";
    case 0xB0: return "cmpxchg Eb,Gb";
    case 0xB1: return "cmpxchg Ev,Gv";
    case 0xB2: return "lss Gv,Mp";
    case 0xB3: return "btr Ev,Gv";
    case 0xB4: return "lfs Gv,Mp";
    case 0xB5: return "lgs Gv,Mp";
    case 0xB6: return "movzx Gv,Eb";
    case 0xB7: return "movzx Gv,Ew";
    case 0xBA: return "#9 Ev,Ib";
    case 0xBB: return "btc Ev,Gv";
    case 0xBC: return "bsf Gv,Ev";
    case 0xBD: return "bsr Gv,Ev";
    case 0xBE: return "movsx Gv,Eb";
    case 0xBF: return "movsx Gv,Ew";
    case 0xC0: return "xadd Eb,Gb";
    case 0xC1: return "xadd Ev,Gv";
    default: return nullptr;
    }
}

const char* const kEscMem[8][8] = {
    {"fadd dword", "fmul dword", "fcom dword", "fcomp dword", "fsub dword", "fsubr dword", "fdiv dword", "fdivr dword"},
    {"fld dword", nullptr, "fst dword", "fstp dword", "fldenv", "fldcw word", "fnstenv", "fnstcw word"},
    {"fiadd dword", "fimul dword", "ficom dword", "ficomp dword", "fisub dword", "fisubr dword", "fidiv dword", "fidivr dword"},
    {"fild dword", nullptr, "fist dword", "fistp dword", nullptr, "fld tbyte", nullptr, "fstp tbyte"},
    {"fadd qword", "fmul qword", "fcom qword", "fcomp qword", "fsub qword", "fsubr qword", "fdiv qword", "fdivr qword"},
    {"fld qword", nullptr, "fst qword", "fstp qword", "frstor", nullptr, "fnsave", "fnstsw word"},
    {"fiadd word", "fimul word", "ficom word", "ficomp word", "fisub word", "fisubr word", "fidiv word", "fidivr word"},
    {"fild word", nullptr, "fist word", "fistp word", "fbld tbyte", "fild qword", "fbstp tbyte", "fistp qword"},
};
// Register forms: '1' = "op st,st(i)", '2' = "op st(i),st", '3' = "op st(i)".
const char* const kEscReg[8][8] = {
    {"1fadd", "1fmul", "1fcom", "1fcomp", "1fsub", "1fsubr", "1fdiv", "1fdivr"},
    {"3fld", "3fxch", nullptr, "3fstp", nullptr, nullptr, nullptr, nullptr},
    {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
    {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
    {"2fadd", "2fmul", "1fcom", "1fcomp", "2fsubr", "2fsub", "2fdivr", "2fdiv"},
    {"3ffree", "3fxch", "3fst", "3fstp", "3fucom", "3fucomp", nullptr, nullptr},
    {"2faddp", "2fmulp", "1fcomp", nullptr, "2fsubrp", "2fsubp", "2fdivrp", "2fdivp"},
    {"3ffreep", "3fxch", "3fstp", "3fstp", nullptr, nullptr, nullptr, nullptr},
};
const char* const kD9[32] = {
    "fchs", "fabs", nullptr, nullptr, "ftst", "fxam", nullptr, nullptr,
    "fld1", "fldl2t", "fldl2e", "fldpi", "fldlg2", "fldln2", "fldz", nullptr,
    "f2xm1", "fyl2x", "fptan", "fpatan", "fxtract", "fprem1", "fdecstp", "fincstp",
    "fprem", "fyl2xp1", "fsqrt", "fsincos", "frndint", "fscale", "fsin", "fcos",
};

const char* const kReg8[8] = {"al", "cl", "dl", "bl", "ah", "ch", "dh", "bh"};
const char* const kReg16[8] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
const char* const kReg32[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
const char* const kSeg[8] = {"es", "cs", "ss", "ds", "fs", "gs", "?s", "?s"};

struct Decoder {
    const u8* p;
    size_t avail;
    u32 ip;
    bool big;
    std::string* out;  // null: only the length is wanted
    size_t pos = 0;
    bool o32 = false, a32 = false, shortRead = false;
    int seg = -1;
    u8 opcode = 0;
    bool haveModrm = false;
    bool crForm = false;   // MOV to/from control registers: rm always names a register
    u8 modrm = 0;
    std::string mem = {};  // text of the memory operand without size

    u8 byte() {
        if (pos >= avail) { shortRead = true; return 0; }
        return p[pos++];
    }
    u32 imm(int n) {
        u32 v = 0;
        for (int i = 0; i < n; i++) v |= u32(byte()) << (8 * i);
        return v;
    }
    static std::string hex(u32 v, int digits = 0) {
        char b[16];
        snprintf(b, sizeof b, "%0*Xh", digits, v);
        return b[0] > '9' ? "0" + std::string(b) : std::string(b);
    }
    static std::string disp(s32 d) { return d < 0 ? "-" + hex(u32(-s64(d))) : "+" + hex(u32(d)); }

    void needModrm() {
        if (haveModrm) return;
        haveModrm = true;
        modrm = byte();
        int mod = modrm >> 6, rm = modrm & 7;
        if (mod == 3 || crForm) return;
        std::string t;
        if (!a32) {
            static const char* const kBase[8] = {"bx+si", "bx+di", "bp+si", "bp+di", "si", "di", "bp", "bx"};
            if (mod == 0 && rm == 6) { u32 d = imm(2); if (out) t = hex(d, 4); }
            else {
                if (out) t = kBase[rm];
                if (mod == 1) { s32 d = s8(byte()); if (out) t += disp(d); }
                if (mod == 2) { s32 d = s16(imm(2)); if (out) t += disp(d); }
            }
        } else {
            if (rm == 4) {
                u8 sib = byte();
                int b = sib & 7, i = sib >> 3 & 7;
                if (b == 5 && mod == 0) { u32 d = imm(4); if (out) t = hex(d, 8); }
                else if (out) t = kReg32[b];
                if (i != 4 && out) t += std::string("+") + kReg32[i] + (sib >> 6 ? "*" + std::to_string(1 << (sib >> 6)) : "");
            } else if (rm == 5 && mod == 0) { u32 d = imm(4); if (out) t = hex(d, 8); }
            else if (out) t = kReg32[rm];
            if (mod == 1) { s32 d = s8(byte()); if (out) t += disp(d); }
            if (mod == 2) { s32 d = s32(imm(4)); if (out) t += disp(d); }
        }
        if (out) mem = segPrefix() + "[" + t + "]";
    }
    std::string segPrefix() const { return seg >= 0 ? std::string(kSeg[seg]) + ":" : std::string(); }
    const char* regName(int r, char size) const {
        if (size == 'b') return kReg8[r];
        if (size == 'w' || (size == 'v' && !o32)) return kReg16[r];
        return kReg32[r];
    }
    std::string operand(char kind, char size, bool sizeKnown) {
        switch (kind) {
        case 'E': case 'M': {
            needModrm();
            if (modrm >= 0xC0) return regName(modrm & 7, size);
            if (!out) return {};
            const char* sz = "";
            if (!sizeKnown) switch (size) {
                case 'b': sz = "byte "; break;
                case 'w': sz = "word "; break;
                case 'v': sz = o32 ? "dword " : "word "; break;
                default: break;
            }
            return sz + mem;
        }
        case 'G': needModrm(); return regName(modrm >> 3 & 7, size);
        case 'R': needModrm(); return kReg32[modrm & 7];
        case 'S': needModrm(); return kSeg[modrm >> 3 & 7];
        case 'C': needModrm(); return "cr" + std::to_string(modrm >> 3 & 7);
        case 'D': needModrm(); return "dr" + std::to_string(modrm >> 3 & 7);
        case 'Z': return regName(opcode & 7, size);
        case 'I':
            if (size == 'b') return hex(imm(1), 2);
            if (size == 'w') return hex(imm(2), 4);
            if (size == 's') { s32 v = s8(imm(1)); return v < 0 ? "-" + hex(u32(-v)) : hex(u32(v)); }
            return o32 ? hex(imm(4), 8) : hex(imm(2), 4);
        case 'J': {
            s32 d = size == 'b' ? s8(imm(1)) : o32 ? s32(imm(4)) : s16(imm(2));
            u32 t = ip + u32(pos) + u32(d);
            return o32 ? hex(t, 8) : hex(t & 0xFFFF, 4);
        }
        case 'O': { u32 d = imm(a32 ? 4 : 2); return segPrefix() + "[" + hex(d, a32 ? 8 : 4) + "]"; }
        case 'A': { u32 o = imm(o32 ? 4 : 2); u32 s = imm(2); return hex(s, 4) + ":" + hex(o, o32 ? 8 : 4); }
        default: return "?";
        }
    }

    bool escape() {  // D8..DF
        needModrm();
        int e = opcode & 7, r = modrm >> 3 & 7, i = modrm & 7;
        std::string t;
        if (modrm < 0xC0) {
            if (!kEscMem[e][r]) return false;
            t = std::string(kEscMem[e][r]) + " " + mem;
        } else if (e == 1 && modrm >= 0xE0) {
            if (!kD9[modrm & 31]) return false;
            t = kD9[modrm & 31];
        } else if (e == 1 && modrm == 0xD0) t = "fnop";
        else if (e == 2 && modrm == 0xE9) t = "fucompp";
        else if (e == 3 && modrm >= 0xE0 && modrm <= 0xE4) {
            static const char* const k[] = {"fneni", "fndisi", "fnclex", "fninit", "fnsetpm"};
            t = k[i];
        } else if (e == 6 && modrm == 0xD9) t = "fcompp";
        else if (e == 7 && modrm == 0xE0) t = "fnstsw ax";
        else {
            const char* f = kEscReg[e][r];
            if (!f) return false;
            std::string sti = "st(" + std::to_string(i) + ")";
            t = std::string(f + 1) + " " + (f[0] == '1' ? "st," + sti : f[0] == '2' ? sti + ",st" : sti);
        }
        if (out) *out += t;
        return true;
    }

    // Returns the length; 0 when bytes are missing.
    int run() {
        o32 = a32 = big;
        std::string pre;
        for (;; ) {
            opcode = byte();
            if (shortRead) return 0;
            if (opcode == 0x66) o32 = !big;
            else if (opcode == 0x67) a32 = !big;
            else if ((opcode & 0xE7) == 0x26) seg = opcode >> 3 & 3;
            else if (opcode == 0x64 || opcode == 0x65) seg = opcode - 0x60;
            else if (opcode == 0xF0) pre += "lock ";
            else if (opcode == 0xF2) pre += "repne ";
            else if (opcode == 0xF3) pre += "rep ";
            else break;
            if (pos >= 15) break;
        }
        if (out) out->clear();
        char buf[16];
        const char* f;
        if (opcode >= 0xD8 && opcode <= 0xDF) {
            bool ok = escape();
            if (shortRead) return 0;
            return ok ? int(pos) : invalid();
        }
        if (opcode == 0x0F) { opcode = byte(); f = table0F(opcode, buf); crForm = opcode >= 0x20 && opcode <= 0x23; }
        else f = kMain[opcode];
        if (shortRead) return 0;
        if (!f) return invalid();

        std::string t = pre;
        if (*f == '#') {
            int g = f[1] - '0';
            needModrm();
            const char* name = kGroups[g][modrm >> 3 & 7];
            if (shortRead) return 0;
            if (!name) return invalid();
            t += name;
            f += 2;
            if (g == 4 && (modrm >> 3 & 7) < 2) {
                t += " " + operand('E', opcode & 1 ? 'v' : 'b', false) + "," + operand('I', opcode & 1 ? 'v' : 'b', false);
                f = "";
            }
            if (g == 6 && ((modrm >> 3 & 7) == 3 || (modrm >> 3 & 7) == 5)) f = " En";  // far pointer
        }
        // A register operand tells the size, so memory operands only need "word" and friends without one.
        bool known = strchr(f, 'G') || strchr(f, 'Z') || strchr(f, 'S') || strstr(f, "al") || strstr(f, "eAX");
        if (strstr(f, "movzx") || strstr(f, "movsx") || strstr(f, "sh") == f) known = false;
        for (; *f; f++) {
            if (*f == '%') t += o32 ? "d" : "w";
            else if (*f == '@') { if (o32) t += "d"; }
            else if (*f == '~') {
                if (o32) t = opcode == 0x98 ? "cwde" : "cdq";
            } else if (f[0] == 'e' && f[1] == 'A') { t += o32 ? "eax" : "ax"; f += 2; }
            else if (*f >= 'A' && *f <= 'Z') { t += operand(f[0], f[1], known); f++; }
            else t += *f;
        }
        if (shortRead) return 0;
        // String instructions and XLAT show an override as a prefix.
        if (seg >= 0 && !haveModrm && !(opcode >= 0xA0 && opcode <= 0xA3)) t = std::string(kSeg[seg]) + ": " + t;
        if (out) *out = t;
        return int(pos);
    }
    int invalid() {
        if (out) *out = "db " + hex(p[0], 2);
        return 1;
    }
};

}  // namespace

int disassembleBytes(const u8* p, size_t avail, u32 ip, bool big, std::string* text) {
    Decoder d{p, avail, ip, big, text};
    int n = d.run();
    if (n == 0 && text) *text = "??";
    return n;
}

std::string disassemble(FarPtr at, int* len) {
    std::string t = "??";
    int n = 0;
    const mem::Descriptor& d = mem::desc(at.sel());
    if ((d.flags & mem::kPresent) && at.off() <= d.limit && u64(d.base) + at.off() < mem::kArenaSize) {
        u64 avail = std::min<u64>(u64(d.limit) + 1 - at.off(), mem::kArenaSize - d.base - at.off());
        n = disassembleBytes(mem::g_arena + d.base + at.off(), size_t(avail), at.off(), d.flags & mem::kBig, &t);
    }
    if (len) *len = n;
    return t;
}
