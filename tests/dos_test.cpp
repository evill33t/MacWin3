// Tests for the DOS layer: drives and 8.3 names, INI files, INT 21h/2Fh/31h and the KERNEL file functions.
// Works on a private temporary directory. Needs mw_core plus the DOS files of mw_kernel; the weak
// definitions at the end stand in for the rest of the kernel when that is not linked.
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <sys/acl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>

#include "common/win16_consts.h"
#include "core/api.h"
#include "core/task.h"
#include "kernel/dosfs.h"

static int g_checks = 0, g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
template <class A, class B> static void eq(const A& a, const B& b, const char* what, int line) {
    g_checks++;
    if (a == b) return;
    g_failed++;
    std::string sa, sb;
    if constexpr (std::is_convertible_v<A, std::string>) sa = a; else sa = std::to_string(a);
    if constexpr (std::is_convertible_v<B, std::string>) sb = b; else sb = std::to_string(b);
    printf("FAILED line %d: %s\n    got      \"%s\"\n    expected \"%s\"\n", line, what, sa.c_str(), sb.c_str());
}
#define EQ(a, b) eq(a, b, #a, __LINE__)

static std::string g_root;     // temporary directory
static std::string host(const std::string& rel) { return g_root + "/" + rel; }

static void spit(const std::string& path, const std::string& data) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { printf("cannot create %s\n", path.c_str()); return; }
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}
static std::string slurp(const std::string& path) {
    std::string o;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        char b[4096];
        for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) o.append(b, n);
        fclose(f);
    }
    return o;
}
static bool onDisk(const std::string& path) { struct stat st; return lstat(path.c_str(), &st) == 0; }
static std::set<std::string> namesOnDisk(const std::string& dir) {     // exact spelling
    std::set<std::string> o;
    std::string cmd = "/bin/ls '" + dir + "'";
    if (FILE* p = popen(cmd.c_str(), "r")) {
        char b[1024];
        while (fgets(b, sizeof b, p)) { b[strcspn(b, "\n")] = 0; o.insert(b); }
        pclose(p);
    }
    return o;
}

// ---- INT 21h through the interpreter's interrupt hook ----------------------------------------------
struct Guest {
    u16 sel = 0;
    Guest() {
        u32 base = mem::linearAlloc(0x10000);
        sel = mem::allocSelectors(1);
        mem::setDescriptor(sel, base, 0xFFFF, mem::kPresent | mem::kWritable, 0);
    }
    FarPtr at(u16 off) const { return FarPtr(sel, off); }
    FarPtr str(u16 off, const std::string& s) const { mem::putStr(at(off), s, s.size() + 1); return at(off); }
};
static bool dosCall(u16 ax, u16 bx = 0, u16 cx = 0, FarPtr dsdx = {}, FarPtr esdi = {}) {
    Cpu& c = cpu();
    c.ax(ax); c.bx(bx); c.cx(cx); c.dx(dsdx.off()); c.di(esdi.off());
    c.loadSeg(S_DS, dsdx.sel());
    if (esdi.sel()) c.loadSeg(S_ES, esdi.sel());
    c.cf = false;
    cpuInterrupt(c, 0x21);
    return !c.cf;
}

static void testNames() {
    spit(host("d/My long letter.txt"), "one");
    usleep(2000);
    spit(host("d/My long story.txt"), "two");
    spit(host("d/readme.txt"), "three");
    spit(host("d/M\xC3\xBCller \xC3\x9C" "bersicht.doc"), "four");       // composed
    spit(host("d/Cafe\xCC\x81.txt"), "five");                              // decomposed e-acute
    spit(host("d/.hidden"), "x");
    spit(host("d/archive.tar.gz"), "six");
    spit(host("d/no extension here"), "seven");
    spit(host("d/con.txt"), "eight");
    spit(host("d/a+b=c.txt"), "nine");
    mkdir(host("d/Some Folder.app").c_str(), 0755);
    spit(host("d/Some Folder.app/inner file.dat"), "ten");

    EQ(vfs::toDos(host("d/My long letter.txt")), "D:\\MYLONG~1.TXT");
    EQ(vfs::toDos(host("d/My long story.txt")), "D:\\MYLONG~2.TXT");
    EQ(vfs::toDos(host("d/readme.txt")), "D:\\README.TXT");
    EQ(vfs::toDos(host("d/M\xC3\xBCller \xC3\x9C" "bersicht.doc")), "D:\\MULLER~1.DOC");
    EQ(vfs::toDos(host("d/archive.tar.gz")), "D:\\ARCHIV~1.GZ");
    EQ(vfs::toDos(host("d/no extension here")), "D:\\NOEXTE~1");
    EQ(vfs::toDos(host("d/con.txt")), "D:\\CON~1.TXT");
    EQ(vfs::toDos(host("d/a+b=c.txt")), "D:\\A_B_C~1.TXT");
    EQ(vfs::toDos(host("d/Some Folder.app/inner file.dat")), "D:\\SOMEFO~1.APP\\INNERF~1.DAT");
    EQ(vfs::toDos(host("d/Caf\xC3\xA9.txt")), "D:\\CAF\xC9.TXT");          // NFC query, NFD on disk
    EQ(*vfs::toHost("D:\\CAF\xC9.TXT"), host("d/Cafe\xCC\x81.txt"));

    EQ(*vfs::toHost("d:\\mylong~2.txt"), host("d/My long story.txt"));
    EQ(*vfs::toHost("D:\\My Long STORY.txt"), host("d/My long story.txt"));
    EQ(*vfs::toHost("D:/README.TXT"), host("d/readme.txt"));
    EQ(*vfs::toHost("D:\\SOMEFO~1.APP\\..\\.\\README.TXT"), host("d/readme.txt"));
    CHECK(!vfs::toHost("D:\\NODIR\\X.TXT"));
    CHECK(!vfs::toHost("Q:\\X.TXT"));
    CHECK(!vfs::toHost("\\\\SERVER\\SHARE\\X"));

    // DOS cuts over-long names.
    spit(host("d/LONGFILE.TEX"), "cut");
    std::vector<u8> all;
    CHECK(vfs::readAll("D:\\LONGFILENAME.TEXT", all) && all.size() == 3);
    EQ(vfs::fullPath("D:\\longfilename.text"), "D:\\LONGFILE.TEX");
    EQ(vfs::fullPath("d:\\my long letter.txt"), "D:\\MYLONG~1.TXT");

    // An alias handed out survives deletion, and a file added later never takes it.
    spit(host("d/My long aaa.txt"), "new");
    EQ(vfs::toDos(host("d/My long letter.txt")), "D:\\MYLONG~1.TXT");
    EQ(vfs::toDos(host("d/My long aaa.txt")), "D:\\MYLONG~3.TXT");
    CHECK(dos::remove("D:\\MYLONG~1.TXT"));
    CHECK(!onDisk(host("d/My long letter.txt")));
    int h = vfs::create("D:\\MYLONG~1.TXT", 0);
    CHECK(h >= 5);
    CHECK(vfs::write(h, "again", 5) == 5);
    CHECK(vfs::close(h));
    EQ(slurp(host("d/My long letter.txt")), "again");
    CHECK(namesOnDisk(host("d")).count("My long letter.txt"));

    // Save panel: a new long name is reserved and really created.
    EQ(vfs::toDos(host("d/Quarterly report 1992.wri")), "D:\\QUARTE~1.WRI");
    EQ(vfs::toDos(host("d/Quarterly report 1992.wri")), "D:\\QUARTE~1.WRI");
    h = vfs::create("D:\\QUARTE~1.WRI", 0);
    CHECK(h > 0 && vfs::close(h));
    CHECK(namesOnDisk(host("d")).count("Quarterly report 1992.wri"));
    // Safe-save dance with a temporary and a backup.
    h = vfs::create("D:\\QUARTE~1.TMP", 0);
    vfs::write(h, "v2", 2);
    vfs::close(h);
    CHECK(dos::rename("D:\\QUARTE~1.WRI", "D:\\QUARTE~1.BAK"));
    CHECK(dos::rename("D:\\QUARTE~1.TMP", "D:\\QUARTE~1.WRI"));
    EQ(slurp(host("d/Quarterly report 1992.wri")), "v2");
    CHECK(namesOnDisk(host("d")).count("Quarterly report 1992.bak"));
    EQ(vfs::toDos(host("d/Letter.txt")), "D:\\LETTER.TXT");
    h = vfs::create("D:\\LETTER.TXT", 0);
    vfs::close(h);
    CHECK(namesOnDisk(host("d")).count("Letter.txt"));           // spelling from the panel kept
    // A name typed by the program keeps its case.
    h = vfs::create("D:\\Plain.Doc", 0);
    vfs::close(h);
    CHECK(namesOnDisk(host("d")).count("Plain.Doc"));

    // Relative paths, current directory, drives.
    CHECK(dos::changeDir("D:\\SOMEFO~1.APP"));
    sched::cur()->curDrive = 3;
    EQ(vfs::fullPath("inner file.dat"), "D:\\SOMEFO~1.APP\\INNERF~1.DAT");
    EQ(vfs::fullPath("..\\readme.txt"), "D:\\README.TXT");
    EQ(vfs::fullPath("..\\..\\.."), "D:\\");
    EQ(vfs::fullPath("C:"), "C:\\");
    EQ(vfs::fullPath("*.TXT"), "D:\\SOMEFO~1.APP\\*.TXT");
    CHECK(dos::changeDir("D:\\"));
    sched::cur()->curDrive = 2;

    // Deep folders get their own drive letter.
    std::string deep = host("d");
    for (const char* n : {"alphabet1", "alphabet2", "alphabet3", "alphabet4", "alphabet5", "alphabet6", "alphabet7", "alphabet8"}) {
        deep += "/" + std::string(n);
        mkdir(deep.c_str(), 0755);
    }
    spit(deep + "/note.txt", "deep");
    std::string dd = vfs::toDos(deep + "/note.txt");
    EQ(dd, "E:\\NOTE.TXT");
    EQ(vfs::toDos(deep + "/other.txt"), "E:\\OTHER.TXT");
    CHECK(vfs::readAll(dd, all) && all.size() == 4);
    EQ(kernel::profileString("AutoDrives", "E", "", "MACWIN3.INI"), deep);

    // Write has 64 bytes for the path of a document. One of 64 characters made it crash, and it must also have room
    // for a longer name in the same folder.
    std::string tree = host("d");
    for (const char* n : {"AAAAAAAA", "BBBBBBBB", "CCCCCCCC", "DDDDDDDD", "EEEEEEEE"}) mkdir((tree += std::string("/") + n).c_str(), 0755);
    mkdir((tree + "/GG").c_str(), 0755);
    mkdir((tree + "/GGG").c_str(), 0755);
    EQ(vfs::toDos(tree + "/GG/LETTERXX.TXT").size(), size_t(63));
    EQ(vfs::toDos(tree + "/GG/A.TXT").substr(0, 3), "D:\\");
    EQ(vfs::toDos(tree + "/GGG/LETTERXX.TXT").substr(1), ":\\LETTERXX.TXT");
    EQ(vfs::toDos(tree + "/GGG/A.TXT").substr(1), ":\\A.TXT");
    CHECK(vfs::toDos(tree + "/GG").size() + 13 <= 63);

    // Programs create temporary files in the root of a document's drive. A drive whose root is locked, as Z: is,
    // cannot be the document's.
    mkdir(host("locked").c_str(), 0755);
    mkdir(host("locked/open").c_str(), 0755);
    chmod(host("locked").c_str(), 0555);
    vfs::mount('Y', host("locked"));
    const std::string doc = vfs::toDos(host("locked/open/a.txt"));
    EQ(doc.substr(1), ":\\A.TXT");
    EQ(vfs::driveRoot(doc[0] - 'A'), host("locked/open"));
    chmod(host("locked").c_str(), 0755);
    EQ(vfs::toDos(host("c/WINDOWS/WIN.INI")), "C:\\WINDOWS\\WIN.INI");

    CHECK(vfs::searchPath("WIN.INI") == std::optional<std::string>("C:\\WINDOWS\\WIN.INI"));
    CHECK(!vfs::searchPath("NOSUCH.DLL"));
    EQ(vfs::deviceName("C:\\WINDOWS\\nul"), "NUL");
    EQ(vfs::deviceName("LPT1:"), "LPT1");
    EQ(vfs::deviceName("CONTROL.INI"), "");
}

static void testProfiles() {
    using kernel::profileString, kernel::writeProfileString, kernel::profileInt;
    std::string ini = host("c/WINDOWS/test.ini");
    spit(ini, "; header comment\r\n[Main]\r\nName = \"Quoted value\" \r\n; inside\r\nNum=42\r\nNeg=-7\r\nempty=\r\n\r\n[Other]\r\nx=1\r\n");
    EQ(profileString("main", "NAME", "def", "TEST.INI"), "Quoted value");
    EQ(profileString("Main", "missing", "def", "test.ini"), "def");
    EQ(profileString("Main", "empty", "def", "test.ini"), "");
    EQ(profileInt("Main", "num", 5, "test.ini"), 42);
    EQ(profileInt("Main", "neg", 5, "test.ini"), -7);
    EQ(profileInt("Main", "nope", 5, "test.ini"), 5);
    bool found = false;
    EQ(kernel::profileQuery("Main", nullptr, "test.ini", found), std::string("Name\0Num\0Neg\0empty\0", 19));
    CHECK(found);
    CHECK(writeProfileString("Main", "Num", "43", "test.ini"));
    CHECK(writeProfileString("Main", "Added", "yes", "test.ini"));
    CHECK(writeProfileString("Main", "Neg", nullptr, "test.ini"));
    CHECK(writeProfileString("New section", "k", "v", "test.ini"));
    EQ(slurp(ini), "; header comment\r\n[Main]\r\nName = \"Quoted value\" \r\n; inside\r\nNum=43\r\nempty=\r\nAdded=yes\r\n\r\n[Other]\r\nx=1\r\n\r\n[New section]\r\nk=v\r\n");
    CHECK(writeProfileString("Other", nullptr, nullptr, "test.ini"));
    CHECK(slurp(ini).find("[Other]") == std::string::npos);
    CHECK(slurp(ini).find("[New section]") != std::string::npos);
    // Changed behind our back.
    usleep(2000);
    spit(ini, "[Main]\nNum=99\n");
    EQ(profileInt("Main", "num", 5, "test.ini"), 99);
    CHECK(writeProfileString("Main", "b", "2", "test.ini"));
    EQ(slurp(ini), "[Main]\nNum=99\nb=2\n");
    // New file, WIN.INI default, full paths.
    CHECK(writeProfileString("S", "k", "v", "D:\\fresh.ini"));
    EQ(slurp(host("d/FRESH.INI")), "[S]\r\nk=v\r\n");
    CHECK(!profileString("intl", "sShortDate", "").empty());
    CHECK(profileInt("intl", "iCountry", 0) > 0);
    CHECK(profileString("intl", "sDecimal", "").size() == 1);
    CHECK(profileString("boot", "shell", "", "SYSTEM.INI") == "progman.exe");
    CHECK(namesOnDisk(host("c/WINDOWS")).size() >= 5);
    for (const std::string& n : namesOnDisk(host("c/WINDOWS"))) CHECK(n.find("macwin3-ini") == std::string::npos);
}

static void testInt21(const Guest& g) {
    Cpu& c = cpu();
    CHECK(dosCall(0x3000));
    CHECK(c.al() >= 5);
    dosCall(0x1900);
    EQ(int(c.al()), 2);
    // create, write, seek, read, close
    CHECK(dosCall(0x3C00, 0, 0, g.str(0, "C:\\DATA.BIN")));
    u16 h = c.ax();
    CHECK(h >= 5);
    g.str(0x100, "Hello, DOS world");
    CHECK(dosCall(0x4000, h, 16, g.at(0x100)) && c.ax() == 16);
    c.cx(0); c.dx(7);
    CHECK(dosCall(0x4200, h, 0, FarPtr(g.sel, 7)) && c.ax() == 7 && c.dx() == 0);
    CHECK(dosCall(0x3F00, h, 0xFFFF, g.at(0x200)) && c.ax() == 9);      // short read near the end
    EQ(mem::str(g.at(0x200), 9), "DOS world");
    CHECK(dosCall(0x3F00, h, 10, g.at(0x200)) && c.ax() == 0);
    CHECK(dosCall(0x4202, h, 0xFFFF, FarPtr(g.sel, 0xFFFB)) && c.ax() == 11);   // -5 from the end
    CHECK(dosCall(0x4000, h, 0, g.at(0)) && c.ax() == 0);               // truncate
    CHECK(dosCall(0x4202, h, 0, FarPtr(g.sel, 0)) && c.ax() == 11);
    CHECK(dosCall(0x4400, h) && !(c.dx() & 0x80) && (c.dx() & 0x3F) == 2);
    CHECK(dosCall(0x4400, 1) && (c.dx() & 0x80));
    CHECK(dosCall(0x5701, h, 0x6000, FarPtr(g.sel, 0x1A21)));           // 1993-01-01 12:00
    CHECK(dosCall(0x5700, h) && c.cx() == 0x6000 && c.dx() == 0x1A21);
    CHECK(dosCall(0x4500, h));
    u16 h2 = c.ax();
    CHECK(h2 != h);
    CHECK(dosCall(0x3E00, h));
    CHECK(!dosCall(0x3E00, h) && c.ax() == 6);
    CHECK(dosCall(0x4200, h2));
    CHECK(dosCall(0x3E00, h2));
    CHECK(!dosCall(0x3F00, h2, 1, g.at(0)) && c.ax() == 6);
    EQ(slurp(host("c/DATA.BIN")), "Hello, DOS ");
    // errors
    CHECK(!dosCall(0x3D00, 0, 0, g.str(0, "C:\\NOFILE.X")) && c.ax() == 2);
    CHECK(dosCall(0x5900) && c.ax() == 2 && (c.bx() >> 8) == 8);
    CHECK(!dosCall(0x3D00, 0, 0, g.str(0, "C:\\NODIR\\X")) && c.ax() == 3);
    CHECK(!dosCall(0x3D02, 0, 0, g.str(0, "C:\\WINDOWS")) && c.ax() == 5);
    CHECK(!dosCall(0x3D07, 0, 0, g.str(0, "C:\\DATA.BIN")) && c.ax() == 12);
    CHECK(!dosCall(0x5B00, 0, 0, g.str(0, "C:\\DATA.BIN")) && c.ax() == 80);
    // attributes
    CHECK(dosCall(0x4300, 0, 0, g.at(0)) && c.cx() == 0x20);
    CHECK(dosCall(0x4301, 0, 0x01, g.at(0)));
    CHECK(dosCall(0x4300, 0, 0, g.at(0)) && c.cx() == 0x01);
    CHECK(!dosCall(0x4100, 0, 0, g.at(0)) && c.ax() == 5);
    CHECK(!dosCall(0x3D02, 0, 0, g.at(0)) && c.ax() == 5);
    CHECK(dosCall(0x4301, 0, 0x20, g.at(0)));
    CHECK(getxattr(host("c/DATA.BIN").c_str(), "macwin3.dosattr", nullptr, 0, 0, 0) < 0);
    // rename, delete
    g.str(0x40, "C:\\MOVED.BIN");
    CHECK(dosCall(0x5600, 0, 0, g.at(0), g.at(0x40)));
    CHECK(onDisk(host("c/MOVED.BIN")) && !onDisk(host("c/DATA.BIN")));
    CHECK(!dosCall(0x5600, 0, 0, g.at(0x40), g.str(0x80, "D:\\MOVED.BIN")) && c.ax() == 17);
    CHECK(dosCall(0x4100, 0, 0, g.at(0x40)));
    CHECK(!dosCall(0x4100, 0, 0, g.at(0x40)) && c.ax() == 2);
    // directories
    CHECK(dosCall(0x3900, 0, 0, g.str(0, "C:\\SUB")));
    CHECK(!dosCall(0x3900, 0, 0, g.at(0)) && c.ax() == 5);
    CHECK(dosCall(0x3B00, 0, 0, g.at(0)));
    c.si(0x300);
    CHECK(dosCall(0x4700, 0, 0, FarPtr(g.sel, 0)));
    EQ(mem::str(g.at(0x300)), "SUB");
    CHECK(dosCall(0x3D00, 0, 0, g.str(0x40, "NUL")) && dosCall(0x3E00, c.ax()));
    CHECK(dosCall(0x3D00, 0, 0, g.str(0x40, "C:\\SUB\\NUL")) && dosCall(0x3E00, c.ax()));
    CHECK(!dosCall(0x3D00, 0, 0, g.str(0x40, "C:\\NOSUB\\NUL")));
    CHECK(!dosCall(0x3A00, 0, 0, g.at(0)) && c.ax() == 16);
    CHECK(dosCall(0x3B00, 0, 0, g.str(0x40, "\\")));
    spit(host("c/SUB/.DS_Store"), "finder");
    CHECK(dosCall(0x3A00, 0, 0, g.at(0)));
    CHECK(!onDisk(host("c/SUB")));
    // unique file
    g.str(0, "C:\\WINDOWS\\TEMP\\");
    CHECK(dosCall(0x5A00, 0, 0, g.at(0)));
    dosCall(0x3E00, c.ax());
    CHECK(mem::str(g.at(0)).size() == 24);
    CHECK(dosCall(0x4100, 0, 0, g.at(0)));
    // extended open
    c.si(0x40);
    g.str(0x40, "C:\\EXT.DAT");
    auto ext = [&](u16 action) {
        c.ax(0x6C00); c.bx(2); c.cx(0); c.dx(action); c.si(0x40); c.loadSeg(S_DS, g.sel); c.cf = false;
        cpuInterrupt(c, 0x21);
        return !c.cf;
    };
    CHECK(!ext(0x01) && c.ax() == 2);
    CHECK(ext(0x11) && c.cx() == 2);
    dosCall(0x3E00, c.ax());
    CHECK(ext(0x12) && c.cx() == 3);
    dosCall(0x3E00, c.ax());
    // misc
    CHECK(dosCall(0x3600) && c.ax() != 0xFFFF && u64(c.ax()) * c.cx() * c.dx() < 0x80000000ull && c.bx() < c.dx());
    CHECK(dosCall(0x3800, 0, 0, g.at(0x400)));
    CHECK(mem::rd16(g.at(0x400)) <= 2);
    dosCall(0x2A00);
    CHECK(c.cx() >= 2024 && c.dh() >= 1 && c.dh() <= 12);
    CHECK(!dosCall(0x7160) && c.ax() == 0x7100);
    c.si(0x40);
    g.str(0x40, "readme.txt");
    c.ax(0x6000); c.loadSeg(S_DS, g.sel); c.loadSeg(S_ES, g.sel); c.si(0x40); c.di(0x500); c.cf = false;
    cpuInterrupt(c, 0x21);
    CHECK(!c.cf);
    EQ(mem::str(g.at(0x500)), "C:\\README.TXT");
    // Parse filename into an FCB
    g.str(0x40, " d:*.t?t rest");
    c.ax(0x2901); c.loadSeg(S_DS, g.sel); c.loadSeg(S_ES, g.sel); c.si(0x40); c.di(0x600);
    cpuInterrupt(c, 0x21);
    EQ(int(c.al()), 1);
    CHECK(mem::rd8(g.at(0x600)) == 4);
    EQ(std::string(reinterpret_cast<char*>(mem::ptr(g.at(0x601), 11)), 11), "????????T?T");
    EQ(int(c.si()), 0x48);
    // sharing and locking
    CHECK(dosCall(0x3D12, 0, 0, g.str(0, "C:\\EXT.DAT")));               // exclusive
    u16 a = c.ax();
    CHECK(!dosCall(0x3D40, 0, 0, g.at(0)) && c.ax() == 32);
    dosCall(0x3E00, a);
    CHECK(dosCall(0x3D42, 0, 0, g.at(0)));
    a = c.ax();
    CHECK(dosCall(0x3D42, 0, 0, g.at(0)));
    u16 b = c.ax();
    auto lock = [&](u16 fh, u8 un, u16 off, u16 len) { c.si(0); c.cx(0); return dosCall(u16(0x5C00 | un), fh, 0, FarPtr(g.sel, off), FarPtr(0, len)); };
    CHECK(lock(a, 0, 0, 10));
    CHECK(!lock(b, 0, 5, 10) && c.ax() == 33);
    CHECK(!dosCall(0x4000, b, 4, g.at(0)) && c.ax() == 33);
    CHECK(lock(a, 1, 0, 10));
    CHECK(dosCall(0x4000, b, 4, g.at(0)) && c.ax() == 4);
    dosCall(0x3E00, a);
    dosCall(0x3E00, b);
}

static std::vector<std::string> findAll(const Guest& g, const std::string& pattern, u16 attr) {
    std::vector<std::string> o;
    Cpu& c = cpu();
    dosCall(0x1A00, 0, 0, g.at(0x800));
    g.str(0, pattern);
    for (bool more = dosCall(0x4E00, 0, attr, g.at(0)); more; more = dosCall(0x4F00)) o.push_back(mem::str(g.at(0x81E)));
    if (o.empty() || c.ax() != 18) { if (c.ax() != 18 && c.ax() != 2 && c.ax() != 3) printf("unexpected find error %d\n", c.ax()); }
    std::sort(o.begin(), o.end());
    return o;
}
static std::string joined(const std::vector<std::string>& v) { std::string o; for (auto& s : v) o += (o.empty() ? "" : " ") + s; return o; }

static void testFind(const Guest& g) {
    std::string f = host("d/find");
    mkdir(f.c_str(), 0755);
    for (const char* n : {"a.txt", "ab.txt", "abc.doc", "noext", "A long name.txt", ".dot"}) spit(f + "/" + n, "12345");
    mkdir((f + "/sub").c_str(), 0755);
    EQ(joined(findAll(g, "D:\\FIND\\*.*", 0)), "A.TXT AB.TXT ABC.DOC ALONGN~1.TXT NOEXT");
    EQ(joined(findAll(g, "D:\\FIND\\*.*", 0x10)), ". .. A.TXT AB.TXT ABC.DOC ALONGN~1.TXT NOEXT SUB");
    EQ(joined(findAll(g, "D:\\FIND\\*.TXT", 0)), "A.TXT AB.TXT ALONGN~1.TXT");
    EQ(joined(findAll(g, "D:\\FIND\\?.TXT", 0)), "A.TXT");
    EQ(joined(findAll(g, "D:\\FIND\\A??.*", 0)), "A.TXT AB.TXT ABC.DOC");
    EQ(joined(findAll(g, "D:\\FIND\\*", 0)), "NOEXT");
    EQ(joined(findAll(g, "D:\\FIND\\A*B.TXT", 0)), "A.TXT AB.TXT ALONGN~1.TXT");    // characters behind * are ignored
    EQ(joined(findAll(g, "D:\\FIND\\AB.TXT", 0)), "AB.TXT");
    EQ(joined(findAll(g, "D:\\FIND\\A long name.txt", 0)), "ALONGN~1.TXT");
    EQ(joined(findAll(g, "D:\\FIND\\NOPE.*", 0)), "");
    CHECK(!dosCall(0x4E00, 0, 0, g.str(0, "D:\\NODIR\\*.*")) && cpu().ax() == 3);
    EQ(joined(findAll(g, "C:\\*.*", 8)), "MACWIN3");
    CHECK(dosCall(0x4E00, 0, 0, g.str(0, "D:\\FIND\\A.TXT")));
    CHECK(mem::rd32(g.at(0x800 + 26)) == 5 && mem::rd8(g.at(0x800 + 21)) == 0x20);
    // Two interleaved searches with copied DTAs, deleting while iterating.
    std::vector<std::string> seen;
    g.str(0, "D:\\FIND\\*.*");
    for (bool more = dosCall(0x4E00, 0, 0, g.at(0)); more; more = dosCall(0x4F00)) {
        std::string n = mem::str(g.at(0x81E));
        seen.push_back(n);
        std::vector<u8> save(mem::ptr(g.at(0x800), 43), mem::ptr(g.at(0x800), 43) + 43);
        findAll(g, "C:\\WINDOWS\\*.*", 0x10);
        std::memcpy(mem::ptr(g.at(0x800), 43), save.data(), 43);
        CHECK(dosCall(0x4100, 0, 0, g.str(0x40, "D:\\FIND\\" + n)));
    }
    EQ(int(seen.size()), 5);
    CHECK(onDisk(f + "/.dot"));
}

// ---- documents: what must never happen to the user's files ------------------------------------------
// Another MacWin3 app with the same drives: this program once more, doing what it is told line by line.
struct OtherApp {
    FILE* f;
    OtherApp() {
        char self[PATH_MAX];
        u32 size = sizeof self;
        _NSGetExecutablePath(self, &size);
        f = popen(("'" + std::string(self) + "' other '" + g_root + "'").c_str(), "r+");
    }
    ~OtherApp() { pclose(f); }
    OtherApp(const OtherApp&) = delete;
    void tell(const std::string& s) { fprintf(f, "%s\n", s.c_str()); fflush(f); }
    std::string reply() {
        char b[4096];
        if (!fgets(b, sizeof b, f)) return "<no reply>";
        b[strcspn(b, "\n")] = 0;
        return b;
    }
    std::string ask(const std::string& s) { tell(s); return reply(); }
};
static void writeKeys(const std::string& tag, int n) {
    for (int i = 0; i < n; i++) kernel::writeProfileString(tag, ("k" + std::to_string(i)).c_str(), "v", "SHARED.INI");
}
static bool saveNew(const std::string& dosPath, const std::string& text) {
    const int h = vfs::create(dosPath, 0);
    return h >= 0 && vfs::write(h, text.data(), u32(text.size())) == int(text.size()) && vfs::close(h);
}
static void beOtherApp() {
    char b[4096];
    int h = -1;
    while (fgets(b, sizeof b, stdin)) {
        b[strcspn(b, "\n")] = 0;
        const std::string line = b, word = line.substr(0, line.find(' ')), rest = line.size() > word.size() ? line.substr(word.size() + 1) : "";
        std::string r = "ok";
        if (word == "dos") r = text::toUtf8(vfs::toDos(rest));
        if (word == "host") r = vfs::toHost(rest).value_or("");
        if (word == "open") { h = dos::openEx(rest.substr(3), u8(strtol(rest.c_str(), nullptr, 16))); if (h < 0) r = "error " + std::to_string(dos::lastError()); }
        if (word == "close") vfs::close(h);
        if (word == "list") { dos::FindState st; dos::FindData d; for (bool more = dos::findFirst(rest, 0x10, st, d); more; more = dos::findNext(st, d)) {} }
        if (word == "save") r = saveNew(rest, "other") ? "ok" : "error " + std::to_string(dos::lastError());
        if (word == "move") r = dos::rename(rest.substr(0, rest.find(' ')), rest.substr(rest.find(' ') + 1)) ? "ok" : "error " + std::to_string(dos::lastError());
        if (word == "keys") writeKeys(rest, 300);
        printf("%s\n", r.c_str());
        fflush(stdout);
    }
}

// The three ways programs replace a document: by a finished temporary file, the same with a backup, and by keeping the
// old one as a backup and writing a new one under its name.
enum Way { Replace, ReplaceWithBackup, BackupAndCreate };
static bool saveAgain(const std::string& dosPath, const std::string& text, Way way) {
    const std::string tmp = dosPath.substr(0, dosPath.rfind('\\') + 1) + "~WRI0001.TMP", bak = dosPath.substr(0, dosPath.rfind('.')) + ".BAK";
    if (way != BackupAndCreate && !saveNew(tmp, text)) return false;
    if (way != Replace) dos::remove(bak);
    if (!(way == Replace ? dos::remove(dosPath) : dos::rename(dosPath, bak))) return false;
    return way == BackupAndCreate ? saveNew(dosPath, text) : dos::rename(tmp, dosPath);
}
static std::string folder(const std::string& name) { mkdir(host(name).c_str(), 0755); return host(name) + "/"; }

// Names with letters that Windows does not have are all the same in cp1252.
static void testForeignNames() {
    const std::string f = folder("d/foreign");
    spit(f + "Письмо.txt", "the old letter");
    const std::string old = vfs::toDos(f + "Письмо.txt"), fresh = vfs::toDos(f + "Привет.txt");
    CHECK(old != fresh);
    CHECK(saveNew(fresh, "new"));
    EQ(slurp(f + "Письмо.txt"), "the old letter");
    EQ(slurp(f + "Привет.txt"), "new");
    EQ(vfs::toDos(f + "Письмо.txt"), old);
    spit(f + "日本.txt", "one");
    CHECK(vfs::toDos(f + "新規.txt") != vfs::toDos(f + "日本.txt"));
    // A Unicode hyphen becomes "-" in Windows.
    spit(f + "A-B.txt", "minus");
    EQ(vfs::toDos(f + "A-B.txt"), "D:\\FOREIGN\\A-B.TXT");
    CHECK(vfs::toDos(f + "A\u2010B.txt") != "D:\\FOREIGN\\A-B.TXT");
    // Composed or not, and in small letters: one file wherever the volume says so, and one alias.
    spit(f + "Мой \u0439.txt", "short i");
    EQ(vfs::toDos(f + "Мой \u0438\u0306.txt"), vfs::toDos(f + "Мой \u0439.txt"));
    if (onDisk(f + "ПИСЬМО.TXT")) EQ(vfs::toDos(f + "ПИСЬМО.TXT"), old);
    else CHECK(vfs::toDos(f + "ПИСЬМО.TXT") != old);
    // The same goes for names that do not exist yet.
    mkdir(host("Case").c_str(), 0755);
    const bool sensitive = !onDisk(host("case"));
    CHECK((vfs::toDos(f + "Новый.txt") == vfs::toDos(f + "НОВЫЙ.txt")) != sensitive);
    if (sensitive) {
        // Folders that differ in small and capital letters only.
        mkdir(host("case").c_str(), 0755);
        vfs::mount('X', host("Case"));
        spit(host("case/a.txt"), "small");
        spit(host("Case/a.txt"), "capital");
        EQ(vfs::toHost(vfs::toDos(host("case/a.txt"))).value_or(""), host("case/a.txt"));
        vfs::mount('X', "");
        // Two documents, and the path of one must not lead to the other when it is gone.
        spit(f + "Two notes.txt", "capital");
        usleep(2000);
        spit(f + "two notes.txt", "small");
        const std::string capital = vfs::toDos(f + "Two notes.txt"), small = vfs::toDos(f + "two notes.txt");
        CHECK(capital != small);
        { OtherApp a; EQ(a.ask("host " + capital), f + "Two notes.txt"); EQ(a.ask("host " + small), f + "two notes.txt"); }
        unlink((f + "Two notes.txt").c_str());
        { OtherApp a; EQ(a.ask("host " + small), f + "two notes.txt"); EQ(a.ask("save " + capital), "ok"); }
        EQ(slurp(f + "two notes.txt"), "small");
        EQ(slurp(f + "Two notes.txt"), "other");
    }
}

// File Manager moves and copies by short names, which mean something else in every folder.
static bool copyFile(const std::string& from, const std::string& to) {
    char b[100];
    const int in = dos::openEx(from, 0x20), out = in < 0 ? -1 : vfs::create(to, 0), n = out < 0 ? -1 : vfs::read(in, b, sizeof b);
    const bool ok = n >= 0 && vfs::write(out, b, u32(n)) == n;
    if (out >= 0) vfs::close(out);
    if (in >= 0) vfs::close(in);
    return ok;
}
static std::string attribute(const std::string& path, const char* name);
static void testCarriedNames() {
    const std::string a = folder("d/from"), b = folder("d/to");
    struct stat st;
    for (int copy = 0; copy < 2; copy++) {
        const std::string mum = copy ? "My letter to mum.txt" : "My notes for mum.txt", dad = copy ? "My letter to dad.txt" : "My notes for dad.txt";
        auto bring = [&](const std::string& alias) {
            const std::string from = "D:\\FROM\\" + alias, to = "D:\\TO\\" + alias;
            CHECK(copy ? copyFile(from, to) : dos::rename(from, to));
            EQ(vfs::toHost(to).value_or(""), b + mum);
            { OtherApp later; EQ(later.ask("host " + to), b + mum); }
        };
        spit(a + mum, "mum");
        chmod((a + mum).c_str(), 0600);
        const std::string alias = copy ? "MYLETT~1.TXT" : "MYNOTE~1.TXT";
        EQ(vfs::toDos(a + mum), "D:\\FROM\\" + alias);
        // In the other folder the alias belongs to a letter that an earlier session, or this one, has seen.
        spit(b + dad, "dad");
        { OtherApp earlier; EQ(earlier.ask("dos " + b + dad), "D:\\TO\\" + alias); }
        unlink((b + dad).c_str());
        bring(alias);
        CHECK(!onDisk(b + dad));
        EQ(slurp(b + mum), "mum");
        CHECK(stat((b + mum).c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);        // a private letter stays private
        // The letter that comes back gets a path of its own.
        spit(b + dad, "dad again");
        CHECK(vfs::toDos(b + dad) != "D:\\TO\\" + alias);
        EQ(slurp(b + mum), "mum");
        // Its name is there already, under another alias: better a short name than that of another letter.
        unlink((b + mum).c_str());
        unlink((b + dad).c_str());
        spit(a + mum, "mum");
        const std::string old = vfs::toDos(b + mum);
        spit(b + mum, "an older one");
        if (old != "D:\\TO\\" + alias) {
            CHECK(copy ? copyFile("D:\\FROM\\" + alias, "D:\\TO\\" + alias) : dos::rename("D:\\FROM\\" + alias, "D:\\TO\\" + alias));
            EQ(slurp(b + alias), "mum");
            EQ(slurp(b + mum), "an older one");
        }
        for (const std::string& n : {mum, dad, alias}) unlink((b + n).c_str());
    }
    // A copy never gets more rights than the user gives to new files.
    spit(a + "OPEN.TXT", "open");
    chmod((a + "OPEN.TXT").c_str(), 0666);
    const mode_t mask = umask(077);
    CHECK(copyFile("D:\\FROM\\OPEN.TXT", "D:\\TO\\OPEN.TXT"));
    umask(mask);
    CHECK(stat((b + "OPEN.TXT").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    // Deleted a moment ago, as before a program saves again: a letter with a name of its own is not the same letter.
    // A temporary file in another folder, which has just the short name, does take the place of the old one.
    const std::string temp = folder("d/temp");
    for (int copy = 0; copy < 2; copy++) {
        const std::string soup = copy ? "Recipe for soup.txt" : "Cooking soup.txt", cake = copy ? "Recipe for cake.txt" : "Cooking cake.txt";
        auto bring = [&](const std::string& from, const std::string& to) { return copy ? copyFile(from, to) : dos::rename(from, to); };
        spit(a + soup, "soup");
        spit(b + cake, "cake");
        setxattr((b + cake).c_str(), "user.tag", "red", 3, 0, 0);
        const std::string from = vfs::toDos(a + soup), to = vfs::toDos(b + cake), leaf = to.substr(6);
        EQ(from.substr(8), leaf);
        CHECK(saveNew("D:\\TEMP\\" + leaf, "better cake"));
        CHECK(dos::remove(to) && bring("D:\\TEMP\\" + leaf, to));
        EQ(slurp(b + cake), "better cake");
        EQ(attribute(b + cake, "user.tag"), "red");
        CHECK(dos::remove(to) && bring(from, to));
        EQ(slurp(b + soup), "soup");
        CHECK(!onDisk(b + cake));
        EQ(attribute(b + soup, "user.tag"), "<none>");
        EQ(vfs::toHost(to).value_or(""), b + soup);
    }
    // Here the alias still means a letter that is gone, but another app has put one there meanwhile. That one keeps it.
    spit(b + "Poetry one.txt", "one");
    const std::string poem = vfs::toDos(b + "Poetry one.txt").substr(6);
    unlink((b + "Poetry one.txt").c_str());
    for (int i = 0; i < 2; i++) {
        spit(a + "Poetry two.txt", i ? "mine" : "of the other app");
        EQ(vfs::toDos(a + "Poetry two.txt"), "D:\\FROM\\" + poem);
        OtherApp o;
        if (i == 0) EQ(o.ask("move D:\\FROM\\" + poem + " D:\\TO\\" + poem), "ok");
        else {
            CHECK(!dos::rename("D:\\FROM\\" + poem, "D:\\TO\\" + poem) && dos::lastError() == 5);
            CHECK(!copyFile("D:\\FROM\\" + poem, "D:\\TO\\" + poem) && !dos::makeDir("D:\\TO\\" + poem));
        }
        EQ(o.ask("host D:\\TO\\" + poem), b + "Poetry two.txt");
    }
    EQ(slurp(b + "Poetry two.txt"), "of the other app");
    EQ(slurp(a + "Poetry two.txt"), "mine");
    // Next to a document with the same first letters it is not a new kind of that document either.
    spit(a + "Long story one.txt", "one");
    spit(b + "Long story two.doc", "two");
    EQ(vfs::toDos(a + "Long story one.txt"), "D:\\FROM\\LONGST~1.TXT");
    EQ(vfs::toDos(b + "Long story two.doc"), "D:\\TO\\LONGST~1.DOC");
    CHECK(dos::rename("D:\\FROM\\LONGST~1.TXT", "D:\\TO\\LONGST~1.TXT"));
    EQ(slurp(b + "Long story one.txt"), "one");
    // What the user has typed in a panel goes first, also when a program copies its document there.
    spit(a + "Report for mum.txt", "mum");
    const std::string typed = vfs::toDos(b + "Report for dad.txt");
    EQ(typed, "D:\\TO\\REPORT~1.TXT");
    CHECK(vfs::toDos(a + "Report for mum.txt") == "D:\\FROM\\REPORT~1.TXT" && copyFile("D:\\FROM\\REPORT~1.TXT", typed));
    EQ(slurp(b + "Report for dad.txt"), "mum");
    CHECK(!onDisk(b + "Report for mum.txt"));
    // Folders: a copy is made by name only.
    mkdir((b + "Old pictures").c_str(), 0755);
    { OtherApp earlier; EQ(earlier.ask("dos " + b + "Old pictures"), "D:\\TO\\OLDPIC~1"); }
    rmdir((b + "Old pictures").c_str());
    CHECK(dos::makeDir("D:\\TO\\OLDPIC~1"));
    CHECK(!onDisk(b + "Old pictures") && onDisk(b + "OLDPIC~1") && dos::isDir("D:\\TO\\OLDPIC~1"));
    CHECK(dos::makeDir("D:\\TO\\newdir") && namesOnDisk(b).count("newdir"));
}

// The Finder changes a folder while a program has a document of it open and saves it under the path it knows.
static void testFinderChanges() {
    const std::string f = folder("d/finder");
    spit(f + "My letter.txt", "first version");
    const std::string doc = vfs::toDos(f + "My letter.txt");
    EQ(doc, "D:\\FINDER\\MYLETT~1.TXT");
    ::rename((f + "My letter.txt").c_str(), (f + "My letter old version.txt").c_str());
    CHECK(!dos::exists(doc));
    CHECK(saveNew(doc, "second version"));
    EQ(slurp(f + "My letter old version.txt"), "first version");
    EQ(slurp(f + "My letter.txt"), "second version");
    unlink((f + "My letter.txt").c_str());
    spit(f + "My letterhead.txt", "something else");
    CHECK(saveNew(doc, "third version"));
    EQ(slurp(f + "My letterhead.txt"), "something else");
    EQ(slurp(f + "My letter.txt"), "third version");
    // A file with that very name, perhaps from an old disk.
    unlink((f + "My letter.txt").c_str());
    spit(f + "MYLETT~1.TXT", "from the old disk");
    CHECK(saveNew(doc, "fourth version"));
    EQ(slurp(f + "MYLETT~1.TXT"), "from the old disk");
    EQ(slurp(f + "My letter.txt"), "fourth version");
}

// Programs store paths. The next time they must lead to the same document.
static void testNextSession() {
    const std::string f = folder("d/session");
    spit(f + "My long letter one.wri", "one");
    usleep(2000);
    spit(f + "My long letter two.wri", "two");
    std::string one, two;
    {
        OtherApp a;
        one = a.ask("dos " + f + "My long letter one.wri");
        two = a.ask("dos " + f + "My long letter two.wri");
        CHECK(one != two);
    }
    // As the youngest file "one" would get the other alias now.
    unlink((f + "My long letter one.wri").c_str());
    spit(f + "My long letter one.wri", "one again");
    { OtherApp a; EQ(a.ask("host " + one), f + "My long letter one.wri"); EQ(a.ask("host " + two), f + "My long letter two.wri"); }
    unlink((f + "My long letter one.wri").c_str());
    { OtherApp a; EQ(a.ask("open 40 " + one), "error 2"); EQ(a.ask("host " + two), f + "My long letter two.wri"); }
    // Saving keeps the date of creation and with it the age.
    struct stat before, after;
    stat((f + "My long letter two.wri").c_str(), &before);
    for (Way w : {Replace, ReplaceWithBackup, BackupAndCreate}) {
        usleep(2000);
        CHECK(saveAgain(two, "new", w));
        CHECK(stat((f + "My long letter two.wri").c_str(), &after) == 0 && after.st_ino != before.st_ino);
        CHECK(after.st_birthtimespec.tv_sec == before.st_birthtimespec.tv_sec && after.st_birthtimespec.tv_nsec == before.st_birthtimespec.tv_nsec);
    }
    for (const std::string& n : namesOnDisk(host("d/session"))) CHECK(n.starts_with("My long letter two."));
    // A name for which half a line was written, and the line behind it.
    int fd = ::open(host("c/.macwin3-names").c_str(), O_WRONLY | O_APPEND);
    CHECK(fd >= 0 && ::write(fd, "/half a li", 10) == 10);
    ::close(fd);
    spit(f + "Another letter.wri", "x");
    const std::string another = vfs::toDos(f + "Another letter.wri");
    unlink((f + "Another letter.wri").c_str());
    spit(f + "Another list.wri", "y");
    { OtherApp a; EQ(a.ask("host " + another), f + "Another letter.wri"); }
}

static void testTwoApps() {
    const std::string f = folder("d/two apps");
    OtherApp other;
    // Both are about to save something new under similar names.
    spit(f + "Plan.txt", "plan");
    const std::string mine = vfs::toDos(f + "Report for Anna.txt"), theirs = other.ask("dos " + f + "Report for Bert.txt");
    CHECK(mine != theirs);
    CHECK(saveNew(mine, "Anna"));
    EQ(other.ask("save " + theirs), "ok");
    EQ(slurp(f + "Report for Anna.txt"), "Anna");
    EQ(slurp(f + "Report for Bert.txt"), "other");
    EQ(*vfs::toHost(theirs), f + "Report for Bert.txt");
    { OtherApp later; EQ(later.ask("host " + mine), f + "Report for Anna.txt"); EQ(later.ask("host " + theirs), f + "Report for Bert.txt"); }
    // Each app has looked at the folder when it held other files, so they count the names differently. One path must not
    // lead to two documents all the same, or a list of recent files opens the wrong one in the next session.
    const std::string g = folder("d/two counts");
    spit(g + "My letter to Anna.txt", "Anna");
    usleep(2000);
    spit(g + "My letter to Bert.txt", "Bert");
    other.ask("host D:\\TWOCOU~1\\NOTHING.TXT");                  // Anna is number one there, and nobody has used it
    unlink((g + "My letter to Anna.txt").c_str());
    const std::string bert = vfs::toDos(g + "My letter to Bert.txt");
    spit(g + "My letter to Anna.txt", "Anna again");
    const std::string anna = other.ask("dos " + g + "My letter to Anna.txt");
    CHECK(anna != bert);
    EQ(other.ask("host " + bert), g + "My letter to Bert.txt");
    { OtherApp later; EQ(later.ask("host " + bert), g + "My letter to Bert.txt"); EQ(later.ask("host " + anna), g + "My letter to Anna.txt"); }
    // The other app has even shown its names in a list. They stay right there, but no path of them is given out.
    spit(g + "My notes for Anna.txt", "Anna");
    usleep(2000);
    spit(g + "My notes for Bert.txt", "Bert");
    other.ask("list D:\\TWOCOU~1\\*.*");
    unlink((g + "My notes for Anna.txt").c_str());
    const std::string bert2 = vfs::toDos(g + "My notes for Bert.txt");
    spit(g + "My notes for Anna.txt", "Anna again");
    const std::string anna2 = other.ask("dos " + g + "My notes for Anna.txt");
    CHECK(anna2 != bert2);
    EQ(other.ask("host " + anna2), g + "My notes for Anna.txt");
    { OtherApp later; EQ(later.ask("host " + bert2), g + "My notes for Bert.txt"); EQ(later.ask("host " + anna2), g + "My notes for Anna.txt"); }
    // Sharing modes.
    const std::string plan = vfs::toDos(f + "Plan.txt");
    auto tryOpen = [&](u8 mode) {
        const int h = dos::openEx(plan, mode);
        if (h < 0) return "error " + std::to_string(dos::lastError());
        vfs::close(h);
        return std::string("ok");
    };
    EQ(other.ask("open 12 " + plan), "ok");                        // for itself alone
    EQ(tryOpen(0x40), "error 32");
    EQ(tryOpen(0x02), "error 5");
    CHECK(!saveNew(plan, "x") && dos::lastError() == 32);
    EQ(slurp(f + "Plan.txt"), "plan");
    other.ask("close");
    EQ(tryOpen(0x12), "ok");
    EQ(other.ask("open 20 " + plan), "ok");                        // reads, others may not write
    EQ(tryOpen(0x40), "ok");
    EQ(tryOpen(0x42), "error 32");
    EQ(tryOpen(0x30), "error 32");                                 // others may not read: one does already
    other.ask("close");
    EQ(other.ask("open 42 " + plan), "ok");
    EQ(tryOpen(0x42), "ok");
    EQ(tryOpen(0x20), "error 32");
    other.ask("close");
    const int h = dos::openEx(plan, 0x12);
    EQ(other.ask("open 40 " + plan), "error 32");
    vfs::close(h);
    EQ(other.ask("open 40 " + plan), "ok");
    other.ask("close");
    // Drive letters for deep folders.
    std::string deep[2] = {host("d"), host("d")};
    for (int i = 0; i < 2; i++)
        for (int k = 0; k < 6; k++) mkdir((deep[i] += (i ? "/deeper folder " : "/a deep folder ") + std::to_string(k)).c_str(), 0755);
    for (const std::string& d : deep) spit(d + "/REPORT.TXT", d);
    const std::string p0 = vfs::toDos(deep[0] + "/REPORT.TXT"), p1 = other.ask("dos " + deep[1] + "/REPORT.TXT");
    CHECK(p0 != p1);
    EQ(p0.substr(1), ":\\REPORT.TXT");
    EQ(p1.substr(1), ":\\REPORT.TXT");
    EQ(other.ask("dos " + deep[0] + "/REPORT.TXT"), p0);
    { OtherApp later; EQ(later.ask("host " + p0), deep[0] + "/REPORT.TXT"); EQ(later.ask("host " + p1), deep[1] + "/REPORT.TXT"); }
    // Settings.
    other.tell("keys theirs");
    writeKeys("mine", 300);
    EQ(other.reply(), "ok");
    int kept = 0;
    for (const char* s : {"mine", "theirs"})
        for (int i = 0; i < 300; i++) kept += kernel::profileString(s, "k" + std::to_string(i), "", "SHARED.INI") == "v";
    EQ(kept, 600);
}

// Windows programs know no symbolic links: they delete a folder by deleting all that is in it.
static void deleteTree(const Guest& g, const std::string& dir) {
    for (const std::string& n : findAll(g, dir + "\\*.*", 0xFF)) {
        if (n == "." || n == "..") continue;
        if (dos::isDir(dir + "\\" + n)) deleteTree(g, dir + "\\" + n);
        else dos::remove(dir + "\\" + n);
    }
    dos::removeDir(dir);
}
static void testLinks(const Guest& g) {
    const std::string precious = folder("precious");
    folder("precious/deeper");
    spit(precious + "IMPORT.TXT", "important");
    spit(precious + "deeper/DEEP.TXT", "deep");
    const std::string v = folder("d/victim");
    spit(v + "OLD.TXT", "old");
    folder("d/victim/sub");
    CHECK(symlink("../../precious", (v + "link").c_str()) == 0);
    CHECK(symlink("../../precious/IMPORT.TXT", (v + "import.txt").c_str()) == 0);
    CHECK(symlink("nowhere", (v + "sub/dangling").c_str()) == 0);
    EQ(joined(findAll(g, "D:\\VICTIM\\*.*", 0x10)), ". .. IMPORT.TXT OLD.TXT SUB");
    EQ(joined(findAll(g, "D:\\VICTIM\\*.*", 0xFF)), ". .. IMPORT.TXT OLD.TXT SUB");
    EQ(joined(findAll(g, "D:\\VICTIM\\LINK", 0x10)), "LINK");             // but it can be used by its name
    CHECK(dos::exists("D:\\VICTIM\\LINK\\DEEPER\\DEEP.TXT"));
    dos::FindState st;
    dos::FindData fd;
    int links = 0;
    for (bool more = dos::findFirst("D:\\VICTIM\\*.*", dos::kDirectory | dos::kLinks, st, fd); more; more = dos::findNext(st, fd)) links += fd.name == "LINK";
    EQ(links, 1);                                                          // the lists of the file dialogs
    CHECK(!dos::removeDir("D:\\VICTIM\\LINK") && onDisk(v + "link"));
    deleteTree(g, "D:\\VICTIM");
    CHECK(!onDisk(host("d/victim")));
    EQ(slurp(precious + "IMPORT.TXT"), "important");
    EQ(slurp(precious + "deeper/DEEP.TXT"), "deep");
    // What the user can see in the Finder only keeps the folder, and then all of it.
    const std::string k = folder("d/keeper");
    spit(k + ".DS_Store", "finder");
    spit(k + ".secret", "mine");
    symlink("../../precious", (k + "link").c_str());
    CHECK(!dos::removeDir("D:\\KEEPER"));
    CHECK(onDisk(k + ".DS_Store") && onDisk(k + ".secret") && onDisk(k + "link"));
}

static std::string attribute(const std::string& path, const char* name) {
    char b[64];
    const ssize_t n = getxattr(path.c_str(), name, b, sizeof b, 0, 0);
    return n < 0 ? "<none>" : std::string(b, size_t(n));
}
static std::string aclText(const std::string& path) {
    acl_t acl = acl_get_file(path.c_str(), ACL_TYPE_EXTENDED);
    if (!acl) return "";
    char* t = acl_to_text(acl, nullptr);
    std::string s = t ? t : "";
    acl_free(t);
    acl_free(acl);
    return s;
}
static void testReplacedDocuments() {
    const std::string f = folder("d/replaced");
    int n = 0;
    for (Way w : {Replace, ReplaceWithBackup, BackupAndCreate}) {
        const std::string name = "Private letter " + std::to_string(++n), doc = f + name + ".wri";
        spit(doc, "old");
        chmod(doc.c_str(), 0600);
        setxattr(doc.c_str(), "user.tag", "red", 3, 0, 0);
        setxattr(doc.c_str(), "com.apple.metadata:kMDItemComment", "note", 4, 0, 0);
        CHECK(system(("/bin/chmod +a 'everyone deny execute' '" + doc + "'").c_str()) == 0);
        const std::string acl = aclText(doc), dos = vfs::toDos(doc);
        CHECK(!acl.empty());
        for (const char* text : {"new", "newer"}) {
            CHECK(saveAgain(dos, text, w));
            struct stat st;
            CHECK(stat(doc.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
            EQ(slurp(doc), text);
            EQ(attribute(doc, "user.tag"), "red");
            EQ(attribute(doc, "com.apple.metadata:kMDItemComment"), "note");
            EQ(aclText(doc), acl);
        }
        EQ(slurp(f + name + ".bak"), w == Replace ? "" : "new");
    }
    // The folder gives its access list to new files; a document that had none does not get it by being saved.
    spit(f + "Without.wri", "old");
    CHECK(system(("/bin/chmod +a 'everyone allow read,write,file_inherit' '" + f + "'").c_str()) == 0);
    CHECK(saveNew("D:\\REPLACED\\OTHER.WRI", "x") && !aclText(f + "OTHER.WRI").empty());
    CHECK(saveAgain("D:\\REPLACED\\WITHOUT.WRI", "new", Replace));
    EQ(aclText(f + "Without.wri"), "");
    CHECK(system(("/bin/chmod -N '" + f + "'").c_str()) == 0);
    // A new document under the name of another file is not that file.
    spit(f + "NEW.WRI", "not made by a program here");
    dos::remove("D:\\REPLACED\\WITHOUT.WRI");
    setxattr((f + "OTHER.WRI").c_str(), "user.tag", "blue", 4, 0, 0);
    dos::remove("D:\\REPLACED\\OTHER.WRI");
    CHECK(dos::rename("D:\\REPLACED\\NEW.WRI", "D:\\REPLACED\\OTHER.WRI"));
    EQ(attribute(f + "OTHER.WRI", "user.tag"), "<none>");
    // An access list that would lock the program out of its own new file is left out.
    spit(f + "LOCKED.WRI", "old");
    CHECK(system(("/bin/chmod +a 'everyone deny write' '" + f + "LOCKED.WRI'").c_str()) == 0);
    CHECK(saveAgain("D:\\REPLACED\\LOCKED.WRI", "new", Replace));
    const int h = dos::openEx("D:\\REPLACED\\LOCKED.WRI", 2);
    CHECK(h >= 0 && vfs::close(h));

    // Symbolic links: the document behind it is the one that is saved, and a backup has the old text.
    const std::string t = folder("d/real");
    for (Way w : {Replace, ReplaceWithBackup, BackupAndCreate}) {
        const std::string link = f + "LINKED.WRI";
        for (const char* old : {"LINKED.WRI", "LINKED.BAK"}) unlink((f + old).c_str());
        spit(t + "real.wri", "old");
        chmod((t + "real.wri").c_str(), 0640);
        CHECK(symlink("../real/real.wri", link.c_str()) == 0);
        CHECK(saveAgain("D:\\REPLACED\\LINKED.WRI", "new", w));
        struct stat st;
        CHECK(lstat(link.c_str(), &st) == 0 && S_ISLNK(st.st_mode));
        EQ(slurp(t + "real.wri"), "new");
        CHECK(stat((t + "real.wri").c_str(), &st) == 0 && (st.st_mode & 0777) == 0640);
        if (w == Replace) continue;
        CHECK(lstat((f + "LINKED.BAK").c_str(), &st) == 0 && S_ISREG(st.st_mode));
        EQ(slurp(f + "LINKED.BAK"), "old");
    }
    // The link deleted, and then something new under its name: the document behind it is not meant.
    CHECK(dos::remove("D:\\REPLACED\\LINKED.WRI"));
    CHECK(saveNew("D:\\REPLACED\\LINKED.WRI", "something else"));
    EQ(slurp(t + "real.wri"), "new");
    EQ(slurp(f + "LINKED.WRI"), "something else");
    // Nobody may write beside the document: the new text is saved all the same.
    unlink((f + "LINKED.WRI").c_str());
    CHECK(symlink("../real/real.wri", (f + "LINKED.WRI").c_str()) == 0);
    chmod(t.c_str(), 0555);
    CHECK(saveAgain("D:\\REPLACED\\LINKED.WRI", "newest", Replace));
    EQ(slurp(f + "LINKED.WRI"), "newest");
    chmod(t.c_str(), 0755);
    for (const std::string& dir : {f, t})
        if (FILE* p = popen(("/bin/ls -A '" + dir + "' | /usr/bin/grep -c macwin3").c_str(), "r")) { int left = -1; CHECK(fscanf(p, "%d", &left) == 1 && left == 0); pclose(p); }
}

static void testBackupNames() {
    const std::string f = folder("d/backups");
    spit(f + "My letter A.txt", "A");
    usleep(2000);
    spit(f + "My letter B.doc", "B");
    const std::string a = vfs::toDos(f + "My letter A.txt"), b = vfs::toDos(f + "My letter B.doc");
    EQ(a, "D:\\BACKUPS\\MYLETT~1.TXT");
    EQ(b, "D:\\BACKUPS\\MYLETT~2.DOC");
    CHECK(saveAgain(b, "B2", BackupAndCreate));
    EQ(slurp(f + "My letter B.bak"), "B");
    CHECK(!onDisk(f + "My letter A.bak"));
    CHECK(saveAgain(a, "A2", ReplaceWithBackup));
    EQ(slurp(f + "My letter A.bak"), "A");
    // The name of a backup would be too long for the disk: then it has the short one.
    const std::string longest(251, 'x');
    spit(f + longest + ".c", "old");
    CHECK(saveAgain(vfs::toDos(f + longest + ".c"), "new", ReplaceWithBackup));
    EQ(slurp(f + longest + ".c"), "new");
}

// Nothing can be remembered. Programs must not notice.
static void testReadOnlyPlaces() {
    const std::string f = folder("d/read only"), w = folder("d/writable");
    spit(f + "My report one.txt", "one");
    spit(f + "My report two.txt", "two");
    spit(w + "My report.txt", "old");
    chmod(f.c_str(), 0555);
    const std::string table = host("c/.macwin3-names"), names = slurp(table);
    chmod(table.c_str(), 0444);
    chmod(host("c").c_str(), 0555);
    {
        OtherApp a;
        CHECK(a.ask("dos " + f + "My report one.txt") != a.ask("dos " + f + "My report two.txt"));
        EQ(a.ask("save " + a.ask("dos " + w + "My report.txt")), "ok");
        EQ(a.ask("save " + a.ask("dos " + w + "My report about it.txt")), "ok");
        CHECK(a.ask("save " + a.ask("dos " + f + "My report.txt")) != "ok");
    }
    CHECK(!names.empty() && slurp(table) == names);
    chmod(host("c").c_str(), 0755);
    chmod(table.c_str(), 0644);
    chmod(f.c_str(), 0755);
    EQ(slurp(w + "My report.txt"), "other");
    EQ(slurp(w + "My report about it.txt"), "other");
    EQ(int(namesOnDisk(host("d/read only")).size()), 2);
    // A folder that may not be listed for a while: the files keep their aliases, and it is looked at again.
    const std::string one = vfs::toDos(f + "My report one.txt");
    chmod(f.c_str(), 0300);
    spit(f + "NEW.TXT", "new");
    EQ(vfs::toHost(one).value_or(""), f + "My report one.txt");
    CHECK(dos::exists("D:\\READON~1\\NEW.TXT"));
    chmod(f.c_str(), 0755);
    dos::FindState st;
    dos::FindData fd;
    CHECK(dos::findFirst("D:\\READON~1\\N*.TXT", 0, st, fd));
}

static void testKernelApi(const Guest& g) {
    using namespace win16;
    auto call = [](const char* name, const api::Args& a) { return api::callFar(api::lookup("KERNEL", name), a); };
    FarPtr name = g.str(0, "win.ini"), of = g.at(0x100);
    s16 h = s16(call("OPENFILE", api::Args().p(name).p(of).w(OF_READ)));       // found by searching
    CHECK(h >= 5);
    EQ(mem::str(of + 8), "C:\\WINDOWS\\WIN.INI");
    CHECK(mem::rd8(of) == 136 && mem::rd8(of + 1) == 1 && mem::rd16(of + 2) == 0);
    CHECK(call("_LREAD", api::Args().w(u16(h)).p(g.at(0x300)).w(9)) == 9u);
    EQ(mem::str(g.at(0x300), 9), "[windows]");
    CHECK(call("_LLSEEK", api::Args().w(u16(h)).d(0).w(2)) > 500);
    CHECK((call("_LCLOSE", api::Args().w(u16(h))) & 0xFFFF) == 0);
    CHECK((call("_LCLOSE", api::Args().w(u16(h))) & 0xFFFF) == 0xFFFF);
    CHECK(s16(call("OPENFILE", api::Args().p(g.str(0, "nofile.zzz")).p(of).w(OF_EXIST))) == -1 && mem::rd16(of + 2) == 2);
    CHECK(s16(call("OPENFILE", api::Args().p(g.str(0, "C:\\NEW.TXT")).p(of).w(OF_CREATE | OF_WRITE))) >= 5);
    CHECK(call("_LCLOSE", api::Args().w(5)) == 0);
    CHECK(s16(call("OPENFILE", api::Args().p(name).p(of).w(OF_REOPEN | OF_EXIST))) >= 5);
    CHECK(s16(call("OPENFILE", api::Args().p(g.str(0, "\\sub\\x.y")).p(of).w(OF_PARSE))) == 0);
    EQ(mem::str(of + 8), "C:\\SUB\\X.Y");
    CHECK(s16(call("OPENFILE", api::Args().p(g.str(0, "C:\\NEW.TXT")).p(of).w(OF_DELETE))) != -1);
    CHECK(!onDisk(host("c/NEW.TXT")));
    // temporary names
    u16 n = u16(call("GETTEMPFILENAME", api::Args().w(0).p(g.str(0, "abcd")).w(0).p(g.at(0x100))));
    char expect[64];
    snprintf(expect, sizeof expect, "C:\\WINDOWS\\TEMP\\~ABC%04X.TMP", n);
    EQ(mem::str(g.at(0x100)), expect);
    CHECK(n && dos::exists(expect));
    // profile functions with buffer limits
    g.str(0, "Main"); g.str(0x20, "default  "); g.str(0x40, "D:\\p.ini"); g.str(0x60, "key"); g.str(0x80, "0123456789");
    CHECK(call("WRITEPRIVATEPROFILESTRING", api::Args().p(g.at(0)).p(g.at(0x60)).p(g.at(0x80)).p(g.at(0x40))) & 1);
    auto get = [&](FarPtr sec, FarPtr key, u16 size) {
        return u16(call("GETPRIVATEPROFILESTRING", api::Args().p(sec).p(key).p(g.at(0x20)).p(g.at(0x200)).w(size).p(g.at(0x40))));
    };
    CHECK(get(g.at(0), g.at(0x60), 100) == 10);
    CHECK(get(g.at(0), g.at(0x60), 5) == 4);
    EQ(mem::str(g.at(0x200)), "0123");
    CHECK(get(g.at(0), g.at(0x80), 100) == 7);
    EQ(mem::str(g.at(0x200)), "default");
    g.str(0x80, "second");
    call("WRITEPRIVATEPROFILESTRING", api::Args().p(g.at(0)).p(g.at(0x80)).p(g.at(0x80)).p(g.at(0x40)));
    CHECK(get(g.at(0), {}, 100) == 10);
    EQ(std::string(reinterpret_cast<char*>(mem::ptr(g.at(0x200), 12)), 12), std::string("key\0second\0\0", 12));
    CHECK(get(g.at(0), {}, 7) == 5);
    EQ(std::string(reinterpret_cast<char*>(mem::ptr(g.at(0x200), 7)), 7), std::string("key\0s\0\0", 7));
    CHECK(u16(call("GETDRIVETYPE", api::Args().w(2))) == DRIVE_FIXED && u16(call("GETDRIVETYPE", api::Args().w(0))) == 0);
}

static void testInt31(const Guest& g) {
    Cpu& c = cpu();
    auto i31 = [&](u16 ax, u16 bx = 0, u16 cx = 0, u16 dx = 0) { c.ax(ax); c.bx(bx); c.cx(cx); c.dx(dx); c.cf = false; cpuInterrupt(c, 0x31); return !c.cf; };
    CHECK(i31(0x0400) && c.ax() == 0x005A);
    CHECK(i31(0x0100, 0x20));
    u16 seg = c.ax(), sel = c.dx();
    CHECK(mem::desc(sel).base == u32(seg) << 4 && mem::desc(sel).limit == 0x1FF);
    mem::wr32(FarPtr(sel, 0x10), 0x12345678);
    CHECK(i31(0x0002, seg));
    CHECK(mem::rd32(FarPtr(c.ax(), 0x10)) == 0x12345678);
    // Simulated real mode interrupt: INT 21h AH=30h, and a file name in a real mode segment.
    mem::putStr(FarPtr(sel, 0), "C:\\WINDOWS\\WIN.INI", 64);
    std::vector<u8> r(50, 0);
    auto w16 = [&](int off, u16 v) { std::memcpy(&r[size_t(off)], &v, 2); };
    w16(0x1C, 0x3D00); w16(0x24, seg);
    std::memcpy(mem::ptr(g.at(0x100), 50), r.data(), 50);
    c.loadSeg(S_ES, g.sel); c.di(0x100);
    CHECK(i31(0x0300, 0x21));
    CHECK(!(mem::rd16(g.at(0x120)) & 1) && mem::rd16(g.at(0x11C)) >= 5);
    vfs::close(mem::rd16(g.at(0x11C)));
    CHECK(i31(0x0101, 0, 0, sel));
    CHECK(i31(0x0000, 0, 2));
    u16 s = c.ax();
    CHECK(i31(0x0007, s, 0x0002, 0x3450) && i31(0x0008, s, 0, 0xFF));
    CHECK(i31(0x0006, s) && c.cx() == 2 && c.dx() == 0x3450);
    c.di(0x200);
    CHECK(i31(0x000B, s));
    c.di(0x200);
    CHECK(i31(0x000C, u16(s + 8)) && mem::desc(u16(s + 8)).base == 0x23450);
    CHECK(i31(0x0001, s) && i31(0x0001, u16(s + 8)) && !i31(0x0001, s));
    CHECK(i31(0x0501, 1, 0));
    u32 lin = make32(c.cx(), c.bx());
    CHECK(mem::linearSize(lin) == 0x10000);
    CHECK(i31(0x0502));
    c.di(0x300);
    CHECK(i31(0x0500) && mem::rd32(g.at(0x300)) > 0x100000);
    // A program can give its selectors any limit. Only those of the block go away with it.
    for (u16 function : {0x0101, 0x0102}) {
        CHECK(i31(0x0100, 0x1800));                                // 96 KB
        const u16 dos = c.dx();
        CHECK(i31(0x0000, 0, 4));
        const u16 next = c.ax();
        CHECK(next > dos && i31(0x0008, dos, 0x1FF0, 0xFFFF));
        CHECK(i31(function, 0x1000, 0, dos));
        for (int i = 0; i < 4; i++) CHECK(mem::desc(u16(next + i * 8)).flags & mem::kPresent);
        CHECK(!mem::desc(u16(dos + 8)).flags);
        if (function == 0x0102) CHECK(mem::desc(dos).limit == 0xFFFF && i31(0x0101, 0, 0, dos));
        CHECK(!mem::desc(dos).flags);
        for (int i = 0; i < 4; i++) CHECK(i31(0x0001, u16(next + i * 8)));
    }
    // Neither selectors of the global heap nor memory that did not come from here can be given back.
    const u16 foreign = mem::allocSelectors(1);
    const u32 theirs = mem::linearAlloc(0x100);
    mem::setDescriptor(foreign, theirs, 0xFF, mem::kPresent | mem::kWritable, 0x1236);
    CHECK(!i31(0x0001, foreign) && mem::valid(FarPtr(foreign, 0)));
    c.si(hi16(theirs)); c.di(lo16(theirs));
    CHECK(!i31(0x0502) && mem::linearSize(theirs) == 0x100);
    c.si(hi16(theirs)); c.di(lo16(theirs));
    CHECK(!i31(0x0503, 1, 0) && mem::linearSize(theirs) == 0x100);
    mem::freeSelectors(foreign, 1);
    mem::linearFree(theirs);
    c.ax(0x1600); cpuInterrupt(c, 0x2F);
    CHECK(c.al() == 3 && c.ah() == 10);
    c.ax(0); cpuInterrupt(c, 0x1A);
    CHECK(make32(c.dx(), c.cx()) < 0x1800B0);
}

// Real guest code: INT 21h hooked through AH=25h with a handler that chains to the original.
static void testGuestCode(const Guest& g) {
    u16 code = mem::allocSelectors(1);
    mem::setDescriptor(code, mem::desc(g.sel).base + 0x4000, 0x3FFF, mem::kPresent | mem::kCode, 0);
    dosCall(0x3521);
    FarPtr old(cpu().es(), cpu().bx());
    static const u8 kMain[] = {0xB4, 0x30, 0xCD, 0x21, 0xCB};                                   // mov ah,30h / int 21h / retf
    static const u8 kHook[] = {0x2E, 0xFF, 0x06, 0x80, 0x00, 0x2E, 0xFF, 0x2E, 0x84, 0x00};     // inc cs:[80h] / jmp far cs:[84h]
    std::memcpy(mem::ptr(g.at(0x4000), sizeof kMain), kMain, sizeof kMain);
    std::memcpy(mem::ptr(g.at(0x4020), sizeof kHook), kHook, sizeof kHook);
    mem::g_ldt[code >> 3].flags |= mem::kWritable;                                               // the hook counts in its code segment
    mem::wrFar(g.at(0x4084), old);
    CHECK((api::callFar(FarPtr(code, 0), {}) & 0xFF) == 5);
    dosCall(0x2521, 0, 0, FarPtr(code, 0x20));
    CHECK((api::callFar(FarPtr(code, 0), {}) & 0xFF) == 5);
    CHECK(mem::rd16(g.at(0x4080)) == 1);
    // The next call goes through the hook as well, so use the handler directly to restore the vector.
    Cpu& c = cpu();
    c.ax(0x2521); c.loadSeg(S_DS, old.sel()); c.dx(old.off());
    kernel::int21(c);
    CHECK((api::callFar(FarPtr(code, 0), {}) & 0xFF) == 5 && mem::rd16(g.at(0x4080)) == 1);
    // Division by zero with an INT 0 handler that skips the two byte DIV instruction.
    static const u8 kDiv[] = {0x31, 0xC9, 0x31, 0xD2, 0xF7, 0xF1, 0xB8, 0x07, 0x00, 0xCB};      // xor cx,cx / xor dx,dx / div cx / mov ax,7 / retf
    static const u8 kSkip[] = {0x55, 0x89, 0xE5, 0x83, 0x46, 0x02, 0x02, 0x5D, 0xCF};           // add word [bp+2],2 / iret
    std::memcpy(mem::ptr(g.at(0x4040), sizeof kDiv), kDiv, sizeof kDiv);
    std::memcpy(mem::ptr(g.at(0x4060), sizeof kSkip), kSkip, sizeof kSkip);
    dosCall(0x2500, 0, 0, FarPtr(code, 0x60));
    CHECK((api::callFar(FarPtr(code, 0x40), {}) & 0xFFFF) == 7);
}

int main(int argc, char** argv) {
    const bool other = argc == 3 && !strcmp(argv[1], "other");       // see OtherApp
    char tmpl[] = "/tmp/macwin3-dos-test-XXXXXX";
    const char* base = getenv("DOS_TEST_DIR");
    std::string t = base ? std::string(base) + "/run-XXXXXX" : tmpl;
    if (other) t = argv[2];
    else if (!mkdtemp(t.data())) { perror("mkdtemp"); return 2; }
    g_root = t;
    char real[PATH_MAX];
    if (realpath(g_root.c_str(), real)) g_root = real;
    mkdir(host("d").c_str(), 0755);
    setenv("HOME", g_root.c_str(), 1);
    mem::init();
    vfs::init(host("c"));
    vfs::mount('D', host("d"));
    api::ModuleDef& m = api::module("KERNEL");
    kernel::registerFileApi(m);
    kernel::dosInit();
    if (other) {
        sched::create([](Task&) { beOtherApp(); });
        sched::waitAll();
        return 0;
    }
    static bool done = false;                              // an exception of the host ends the task, not the program
    sched::create([](Task& task) {
        Guest stack, psp;
        task.psp = psp.sel;
        task.cpu.loadSeg(S_SS, stack.sel);
        task.cpu.sp(0xFFF0);
        Guest g;
        try {
            testNames();
            testProfiles();
            testInt21(g);
            testFind(g);
            testForeignNames();
            testCarriedNames();
            testFinderChanges();
            testNextSession();
            testTwoApps();
            testLinks(g);
            testReplacedDocuments();
            testBackupNames();
            testReadOnlyPlaces();
            testKernelApi(g);
            testInt31(g);
            testGuestCode(g);
        } catch (GuestFault& f) {
            printf("FAILED: guest fault %04x:%04x %s\n", f.sel, f.off, f.what.c_str());
            g_failed++;
        }
        done = true;
    });
    sched::waitAll();
    CHECK(done);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    if (!g_failed) { std::string cmd = "/bin/rm -rf '" + g_root + "'"; if (system(cmd.c_str())) {} }
    else printf("left %s\n", g_root.c_str());
    return g_failed != 0;
}

// ---- stand-ins -----------------------------------------------------------------------------------
#define WEAK __attribute__((weak))
namespace kernel {
WEAK void biosClockNeeded() {}
WEAK u16 winExec(const std::string&, const std::string&, u16, bool) { return 2; }
WEAK u16 globalAlloc(u16, u32 size, u16) {
    u16 s = mem::allocSelectors(1);
    mem::setDescriptor(s, mem::linearAlloc(size), size - 1, mem::kPresent | mem::kWritable, 0);
    return s;
}
WEAK u16 globalReAlloc(u16 h, u32, u16) { return h; }
WEAK u16 globalFree(u16 h) { mem::linearFree(mem::desc(h).base); mem::freeSelectors(h, 1); return 0; }
WEAK FarPtr globalLock(u16 h) { return FarPtr(h, 0); }
WEAK u16 globalHandle(u16 s) { return s; }
}  // namespace kernel
