// Serial ports: the COMM driver and the communication functions of USER, both on top of one port layer.
// COM1..COM9 are connected to Mac devices by the [Ports] section of MACWIN3.INI, for example
//   COM1=/dev/cu.usbserial-110
// Ports without an entry behave like missing hardware. LPT1..LPT3 write to the DOS printer devices.
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <deque>
#include <mutex>
#include <thread>

#include "common/log.h"
#include "common/win16_consts.h"
#include "core/api.h"
#include "core/task.h"
#include "ext/ext.h"
#include "kernel/module.h"
#include "platform/platform.h"
#include "user/user.h"

namespace user { void registerCommApi(api::ModuleDef& m); }

namespace {
using namespace win16;

constexpr int kPorts = 9;
constexpr u16 kLpt = 0x80, WM_COMMNOTIFY_ = 0x0044;
constexpr unsigned long kSetSpeed = _IOW('T', 2, speed_t);   // IOSSIOSPEED: any rate, not only the Bxxx ones

#pragma pack(push, 1)
struct Dcb {
    u8 id = 0;
    u16 baud = 9600;
    u8 byteSize = 8, parity = NOPARITY, stopBits = ONESTOPBIT;
    u16 rlsTimeout = 0, ctsTimeout = 0, dsrTimeout = 0;
    u8 flags1 = 0x01, flags2 = 0;
    u8 xon = 0x11, xoff = 0x13;
    u16 xonLim = 10, xoffLim = 10;
    u8 peChar = 0, eofChar = 0, evtChar = 0;
    u16 txDelay = 0;
    // flags1
    enum : u8 { kBinary = 1, kRtsDisable = 2, kParityCheck = 4, kCtsFlow = 8, kDsrFlow = 0x10, kDtrDisable = 0x80 };
    // flags2
    enum : u8 { kOutX = 1, kInX = 2, kPeChar = 4, kNull = 8, kChEvt = 0x10, kDtrFlow = 0x20, kRtsFlow = 0x40 };
};
#pragma pack(pop)
static_assert(sizeof(Dcb) == 25);

u32 baudRate(u16 v) {
    switch (v) {
    case CBR_110: return 110;     case CBR_300: return 300;     case CBR_600: return 600;     case CBR_1200: return 1200;
    case CBR_2400: return 2400;   case CBR_4800: return 4800;   case CBR_9600: return 9600;   case CBR_14400: return 14400;
    case CBR_19200: return 19200; case CBR_38400: return 38400; case CBR_56000: return 56000;
    case CBR_128000: return 128000; case CBR_256000: return 256000;
    default: return v;
    }
}

// Memory the program may look at directly, one block per port: the event word, 35 bytes further the modem
// status register (many terminal programs read it there), and the DCB.
enum : u16 { kEventWord = 0, kModemStatus = 35, kDcbOff = 64, kBlock = 96 };

struct Port {
    int fd = -1;
    int file = -1;                        // LPT: DOS file handle
    Task* owner = nullptr;
    std::thread thread;
    int wakePipe[2] = {-1, -1};
    std::mutex mu;                        // everything below
    bool stop = false, gone = false;
    std::deque<u8> rx, tx;
    size_t rxSize = 0, txSize = 0;
    int unget = -1, urgent = -1;          // UngetCommChar, TransmitCommChar
    u16 errors = 0, mask = 0;
    bool txHeld = false, breakOn = false;
    int modem = 0;                        // last TIOCMGET result
    Dcb dcb;
    u8* block = nullptr;                  // host address of the guest block
    HWND16 notify = 0;
    int rxTrigger = -1, txTrigger = -1;
    bool rxArmed = true, txArmed = true;
    u16 posted = 0;                       // CN_ bits on their way to the window
    int markState = 0;                    // PARMRK decoder
};
std::array<Port, kPorts> g_port;
std::array<Port, 3> g_lpt;
u16 g_block[kPorts + 3];

Port* portFrom(u16 cid) {
    if (cid < kPorts) return &g_port[cid];
    if (cid >= kLpt && cid < kLpt + 3) return &g_lpt[size_t(cid - kLpt)];
    return nullptr;
}
bool isOpen(const Port* p) { return p && (p->fd >= 0 || p->file >= 0); }
Port* openPort(u16 cid) { Port* p = portFrom(cid); return isOpen(p) ? p : nullptr; }

FarPtr guestBlock(u16 cid) {
    u16& sel = g_block[cid >= kLpt ? kPorts + cid - kLpt : cid];
    if (!sel) {
        u32 base = mem::linearAlloc(kBlock);
        sel = base ? mem::allocSelectors(1) : 0;
        if (!sel) return {};
        mem::setDescriptor(sel, base, kBlock - 1, mem::kPresent | mem::kWritable);
    }
    return FarPtr(sel, 0);
}

// ---- notifications (p.mu held) -------------------------------------------------------------------
void notifyLocked(u16 cid, Port& p, u16 code) {
    if (!p.notify || (p.posted & code)) return;
    p.posted |= code;
    InputEvent e;
    e.type = InputEvent::Call;
    e.call = [cid, code] {
        Port* q = portFrom(cid);
        HWND16 h = 0;
        {
            std::lock_guard<std::mutex> lk(q->mu);
            if (!(q->posted & code)) return;
            q->posted &= u16(~code);
            h = q->notify;
        }
        if (h) user::postMsg(h, WM_COMMNOTIFY_, cid, code);
    };
    hostevents::post(std::move(e));
}
void setEvents(u16 cid, Port& p, u16 ev) {
    ev &= p.mask;
    if (!ev) return;
    u16 w;
    std::memcpy(&w, p.block + kEventWord, 2);
    bool fresh = ev & ~w;
    w |= ev;
    std::memcpy(p.block + kEventWord, &w, 2);
    if (fresh) notifyLocked(cid, p, CN_EVENT);
}
void checkTriggers(u16 cid, Port& p, bool timedOut) {
    if (p.rxTrigger >= 0) {
        if (int(p.rx.size()) < std::max(p.rxTrigger, 1)) {
            // Bytes that stay below the limit are reported after a pause.
            if (timedOut && !p.rx.empty() && p.rxArmed) { p.rxArmed = false; notifyLocked(cid, p, CN_RECEIVE); }
            else if (p.rx.empty()) p.rxArmed = true;
        } else if (p.rxArmed) { p.rxArmed = false; notifyLocked(cid, p, CN_RECEIVE); }
    }
    if (p.txTrigger >= 0) {
        if (int(p.tx.size()) >= p.txTrigger) p.txArmed = true;
        else if (p.txArmed) { p.txArmed = false; notifyLocked(cid, p, CN_TRANSMIT); }
    }
}

// ---- device --------------------------------------------------------------------------------------
void modemStatus(u16 cid, Port& p) {
    int now = 0;
    if (ioctl(p.fd, TIOCMGET, &now) != 0) now = TIOCM_CTS | TIOCM_DSR | TIOCM_CD;      // no modem lines: always ready
    int diff = now ^ p.modem;
    p.modem = now;
    u16 ev = 0;
    if (diff & TIOCM_CTS) ev |= EV_CTS;
    if (diff & TIOCM_DSR) ev |= EV_DSR;
    if (diff & TIOCM_CD) ev |= EV_RLSD;
    if ((diff & TIOCM_RI) && (now & TIOCM_RI)) ev |= EV_RING;
    u8 msr = 0;
    if (now & TIOCM_CTS) msr |= 0x10;
    if (now & TIOCM_DSR) msr |= 0x20;
    if (now & TIOCM_RI) msr |= 0x40;
    if (now & TIOCM_CD) msr |= 0x80;
    p.block[kModemStatus] = msr;
    u16 state = u16((now & TIOCM_CTS ? EV_CTSS : 0) | (now & TIOCM_DSR ? EV_DSRS : 0) | (now & TIOCM_CD ? EV_RLSDS : 0));
    if (ev) setEvents(cid, p, u16(ev | state));
}
void store(u16 cid, Port& p, u8 c) {
    if ((p.dcb.flags2 & Dcb::kNull) && !c) return;
    if (p.rx.size() >= p.rxSize) { p.errors |= CE_RXOVER; setEvents(cid, p, EV_ERR); return; }
    p.rx.push_back(c);
    u16 ev = EV_RXCHAR;
    if ((p.dcb.flags2 & Dcb::kChEvt) && c == p.dcb.evtChar) ev |= EV_RXFLAG;
    setEvents(cid, p, ev);
}
// PARMRK: FF FF = the byte FF, FF 00 00 = break, FF 00 c = c arrived with a parity or framing error.
void receive(u16 cid, Port& p, u8 c) {
    switch (p.markState) {
    case 0: if (c == 0xFF) p.markState = 1; else store(cid, p, c); return;
    case 1:
        if (c == 0) { p.markState = 2; return; }
        p.markState = 0;
        store(cid, p, 0xFF);
        if (c != 0xFF) store(cid, p, c);
        return;
    default:
        p.markState = 0;
        if (!c) { p.errors |= CE_BREAK; setEvents(cid, p, EV_BREAK); return; }
        p.errors |= p.dcb.parity != NOPARITY ? CE_RXPARITY : CE_FRAME;
        setEvents(cid, p, u16(EV_ERR | (p.dcb.parity != NOPARITY ? EV_PERR : 0)));
        store(cid, p, p.dcb.flags2 & Dcb::kPeChar ? p.dcb.peChar : c);
    }
}
void portThread(u16 cid) {
    pthread_setname_np("serial port");
    Port& p = g_port[cid];
    auto nextModem = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lk(p.mu);
    while (!p.stop && !p.gone) {
        pollfd f[2] = {{p.fd, 0, 0}, {p.wakePipe[0], POLLIN, 0}};
        // A full queue stops reading only when the other side can be told to wait.
        bool flow = p.dcb.flags2 & (Dcb::kInX | Dcb::kDtrFlow | Dcb::kRtsFlow);
        u8 buf[1024];
        size_t room = !flow ? sizeof buf : p.rx.size() < p.rxSize ? std::min(sizeof buf, p.rxSize - p.rx.size()) : 0;
        if (room) f[0].events |= POLLIN;
        if (p.urgent >= 0 || (!p.tx.empty() && !p.txHeld && !p.breakOn)) f[0].events |= POLLOUT;
        lk.unlock();
        int n = poll(f, 2, 100);
        ssize_t got = 0;
        if (f[1].revents) while (read(p.wakePipe[0], buf, sizeof buf) > 0) {}
        if (f[0].revents & (POLLIN | POLLHUP)) got = read(p.fd, buf, room ? room : 1);
        int why = errno;
        lk.lock();
        if (got > 0) for (ssize_t i = 0; i < got; i++) receive(cid, p, buf[i]);
        if ((got == 0 && (f[0].revents & POLLHUP)) || (got < 0 && why != EAGAIN && why != EINTR) || (f[0].revents & POLLNVAL)) {
            p.gone = true;                                   // adapter unplugged
            p.errors |= CE_IOE;
            setEvents(cid, p, EV_ERR);
        }
        if (!p.gone && (f[0].revents & POLLOUT)) {
            if (p.urgent >= 0) {
                u8 c = u8(p.urgent);
                if (write(p.fd, &c, 1) == 1) p.urgent = -1;
            } else if (!p.tx.empty()) {
                size_t len = std::min<size_t>(p.tx.size(), 256);
                std::copy_n(p.tx.begin(), len, buf);
                ssize_t w = write(p.fd, buf, len);
                if (w > 0) p.tx.erase(p.tx.begin(), p.tx.begin() + w);
                if (p.tx.empty()) setEvents(cid, p, EV_TXEMPTY);
            }
        }
        if (auto now = std::chrono::steady_clock::now(); !p.gone && now >= nextModem) {
            nextModem = now + std::chrono::milliseconds(50);
            modemStatus(cid, p);
        }
        checkTriggers(cid, p, n == 0);
    }
}
void kick(Port& p) { if (p.wakePipe[1] >= 0) { char c = 0; if (write(p.wakePipe[1], &c, 1) < 0) {} } }

void setLines(Port& p, int bits, bool on) {
    if (p.fd >= 0) ioctl(p.fd, on ? TIOCMBIS : TIOCMBIC, &bits);
}
// Applies the DCB; 0 or an IE_ code.
s16 configure(Port& p, const Dcb& d) {
    u32 baud = baudRate(d.baud);
    if (!baud) return s16(IE_BAUDRATE);
    if (d.byteSize < 5 || d.byteSize > 8 || d.parity > SPACEPARITY || d.stopBits > TWOSTOPBITS) return s16(IE_BYTESIZE);
    if (p.fd >= 0) {
        termios t{};
        if (tcgetattr(p.fd, &t) != 0) return s16(IE_HARDWARE);
        cfmakeraw(&t);
        t.c_cflag &= ~tcflag_t(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS | CDTR_IFLOW | CDSR_OFLOW | HUPCL);
        t.c_cflag |= CREAD | CLOCAL;
        static constexpr tcflag_t kSize[4] = {CS5, CS6, CS7, CS8};
        t.c_cflag |= kSize[d.byteSize - 5];
        if (d.parity == ODDPARITY) t.c_cflag |= PARENB | PARODD;
        else if (d.parity == EVENPARITY) t.c_cflag |= PARENB;      // mark and space are sent without parity
        if (d.stopBits != ONESTOPBIT) t.c_cflag |= CSTOPB;
        if (d.flags1 & Dcb::kCtsFlow) t.c_cflag |= CCTS_OFLOW;
        if (d.flags1 & Dcb::kDsrFlow) t.c_cflag |= CDSR_OFLOW;
        if (d.flags2 & Dcb::kRtsFlow) t.c_cflag |= CRTS_IFLOW;
        if (d.flags2 & Dcb::kDtrFlow) t.c_cflag |= CDTR_IFLOW;
        t.c_iflag &= ~tcflag_t(IGNBRK | BRKINT | IXON | IXOFF | IXANY | IGNPAR | INPCK | ISTRIP);
        t.c_iflag |= PARMRK;
        if ((d.flags1 & Dcb::kParityCheck) && d.parity != NOPARITY) t.c_iflag |= INPCK;
        if (d.flags2 & Dcb::kOutX) t.c_iflag |= IXON;
        if (d.flags2 & Dcb::kInX) t.c_iflag |= IXOFF;
        t.c_cc[VSTART] = d.xon;
        t.c_cc[VSTOP] = d.xoff;
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        bool plain = cfsetspeed(&t, baud) == 0 && tcsetattr(p.fd, TCSANOW, &t) == 0;
        if (!plain) {
            cfsetspeed(&t, B9600);
            speed_t s = baud;
            if (tcsetattr(p.fd, TCSANOW, &t) != 0) return s16(IE_HARDWARE);
            if (ioctl(p.fd, kSetSpeed, &s) != 0) return s16(IE_BAUDRATE);
        }
        if (!(d.flags2 & Dcb::kDtrFlow)) setLines(p, TIOCM_DTR, !(d.flags1 & Dcb::kDtrDisable));
        if (!(d.flags2 & Dcb::kRtsFlow)) setLines(p, TIOCM_RTS, !(d.flags1 & Dcb::kRtsDisable));
    }
    std::lock_guard<std::mutex> lk(p.mu);
    u8 id = p.dcb.id;
    p.dcb = d;
    p.dcb.id = id;
    std::memcpy(p.block + kDcbOff, &p.dcb, sizeof(Dcb));
    return 0;
}

s16 openId(u16 cid, u16 inQueue, u16 outQueue) {
    Port* p = portFrom(cid);
    if (!p) return s16(IE_BADID);
    if (isOpen(p)) return s16(IE_OPEN);
    FarPtr block = guestBlock(cid);
    if (!block) return s16(IE_MEMORY);
    p->block = mem::ptr(block, kBlock);
    std::memset(p->block, 0, kBlock);
    p->owner = sched::cur();
    p->rx.clear(); p->tx.clear();
    p->rxSize = std::max<size_t>(inQueue, 16);
    p->txSize = std::max<size_t>(outQueue, 16);
    p->unget = p->urgent = -1;
    p->errors = p->posted = 0;
    p->mask = 0;
    p->stop = p->gone = p->txHeld = p->breakOn = false;
    p->modem = 0;
    p->notify = 0;
    p->rxTrigger = p->txTrigger = -1;
    p->markState = 0;
    p->dcb = Dcb{};
    p->dcb.id = u8(cid);
    if (cid >= kLpt) {
        p->file = vfs::open("LPT" + std::to_string(cid - kLpt + 1), 1);
        std::memcpy(p->block + kDcbOff, &p->dcb, sizeof(Dcb));
        return p->file >= 0 ? s16(cid) : s16(IE_HARDWARE);
    }
    std::string name = "COM" + std::to_string(cid + 1);
    std::string dev = kernel::profileString("Ports", name, "", "MACWIN3.INI");
    if (dev.compare(0, 5, "/dev/") != 0) {
        LOG("comm", "%s is not connected; see [Ports] in MACWIN3.INI", name.c_str());
        return s16(IE_HARDWARE);
    }
    int fd = ::open(dev.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) { WARN("comm", "cannot open %s for %s: %s", dev.c_str(), name.c_str(), strerror(errno)); return s16(IE_HARDWARE); }
    if (!isatty(fd) || ioctl(fd, TIOCEXCL) != 0 || pipe(p->wakePipe) != 0) { ::close(fd); return s16(IE_HARDWARE); }
    for (int e : p->wakePipe) { fcntl(e, F_SETFL, O_NONBLOCK); fcntl(e, F_SETFD, FD_CLOEXEC); }
    p->fd = fd;
    if (configure(*p, p->dcb) != 0) LOG("comm", "%s: default settings refused", dev.c_str());
    tcflush(fd, TCIOFLUSH);
    { std::lock_guard<std::mutex> lk(p->mu); modemStatus(cid, *p); }
    p->thread = std::thread(portThread, cid);
    return s16(cid);
}
void closePort(Port& p) {
    if (p.file >= 0) { vfs::close(p.file); p.file = -1; p.owner = nullptr; return; }
    if (p.fd < 0) return;
    { std::lock_guard<std::mutex> lk(p.mu); p.stop = true; p.notify = 0; p.posted = 0; }
    kick(p);
    p.thread.join();
    if (p.breakOn) ioctl(p.fd, TIOCCBRK);
    tcflush(p.fd, TCIOFLUSH);                    // otherwise close() waits for a stopped line
    ioctl(p.fd, TIOCNXCL);
    ::close(p.fd);
    for (int& e : p.wakePipe) { ::close(e); e = -1; }
    p.fd = -1;
    p.owner = nullptr;
}
// Gives queued output a chance to leave before the port is closed.
void drain(Port& p) {
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (;;) {
        { std::lock_guard<std::mutex> lk(p.mu); if (p.tx.empty() || p.txHeld || p.gone) return; }
        if (std::chrono::steady_clock::now() > end) return;
        sched::wait(std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
    }
}

// ---- operations shared by both interfaces ----------------------------------------------------------
int writePort(Port& p, const u8* data, int n) {
    if (p.file >= 0) return vfs::write(p.file, data, u32(n)) == n ? n : -1;
    int done;
    {
        std::lock_guard<std::mutex> lk(p.mu);
        size_t room = p.txSize > p.tx.size() ? p.txSize - p.tx.size() : 0;
        done = int(std::min<size_t>(size_t(n), room));
        p.tx.insert(p.tx.end(), data, data + done);
        if (done < n) p.errors |= CE_TXFULL;
    }
    kick(p);
    return done;
}
int readPort(Port& p, u8* data, int n) {
    int done = 0;
    bool wasFull;
    {
        std::lock_guard<std::mutex> lk(p.mu);
        wasFull = p.rx.size() >= p.rxSize;
        if (n > 0 && p.unget >= 0) { data[done++] = u8(p.unget); p.unget = -1; }
        size_t take = std::min<size_t>(size_t(n - done), p.rx.size());
        std::copy_n(p.rx.begin(), take, data + done);
        p.rx.erase(p.rx.begin(), p.rx.begin() + long(take));
        done += int(take);
        if (int(p.rx.size()) < std::max(p.rxTrigger, 1)) p.rxArmed = true;
    }
    if (wasFull) kick(p);
    return done;
}
u16 takeError(Port& p, FarPtr stat) {
    std::lock_guard<std::mutex> lk(p.mu);
    if (stat.sel()) {
        u8 st = 0;
        if (!p.tx.empty() && p.fd >= 0) {
            if ((p.dcb.flags1 & Dcb::kCtsFlow) && !(p.modem & TIOCM_CTS)) st |= CSTF_CTSHOLD;
            if ((p.dcb.flags1 & Dcb::kDsrFlow) && !(p.modem & TIOCM_DSR)) st |= CSTF_DSRHOLD;
        }
        if (p.txHeld) st |= CSTF_XOFFHOLD;
        if (p.urgent >= 0) st |= CSTF_TXIM;
        mem::wr8(stat, st);
        mem::wr16(stat + 1, u16(std::min<size_t>(p.rx.size() + (p.unget >= 0), 0xFFFF)));
        mem::wr16(stat + 3, u16(std::min<size_t>(p.tx.size(), 0xFFFF)));
    }
    u16 e = p.errors;
    p.errors = 0;
    return e;
}
u16 takeEvents(Port& p, u16 clear) {
    std::lock_guard<std::mutex> lk(p.mu);
    u16 w;
    std::memcpy(&w, p.block + kEventWord, 2);
    u16 left = w & ~clear;
    std::memcpy(p.block + kEventWord, &left, 2);
    return w;
}
FarPtr setMask(u16 cid, Port& p, u16 mask) {
    std::lock_guard<std::mutex> lk(p.mu);
    p.mask = mask & EV_VALID;
    return guestBlock(cid) + kEventWord;
}
void flushPort(Port& p, bool input) {
    std::lock_guard<std::mutex> lk(p.mu);
    if (input) { p.rx.clear(); p.unget = -1; p.rxArmed = true; if (p.fd >= 0) tcflush(p.fd, TCIFLUSH); }
    else { p.tx.clear(); p.urgent = -1; if (p.fd >= 0) tcflush(p.fd, TCOFLUSH); }
}
s16 sendUrgent(Port& p, u8 c) {
    if (p.file >= 0) return writePort(p, &c, 1) == 1 ? 0 : -1;
    {
        std::lock_guard<std::mutex> lk(p.mu);
        if (p.urgent >= 0) return -1;
        p.urgent = c;
    }
    kick(p);
    return 0;
}
s16 setBreak(Port& p, bool on) {
    if (p.fd < 0) return 0;
    { std::lock_guard<std::mutex> lk(p.mu); p.breakOn = on; }
    ioctl(p.fd, on ? TIOCSBRK : TIOCCBRK);
    kick(p);
    return 0;
}
u32 escapePort(u16 cid, Port* p, u16 func) {
    static constexpr u16 kBase[4] = {0x3F8, 0x2F8, 0x3E8, 0x2E8};
    switch (func) {
    case GETMAXLPT: return kLpt + 2;
    case GETMAXCOM: return 3;
    case GETBASEIRQ:
        if (cid >= 4) return ~0u;
        return make32(kBase[cid], cid & 1 ? 3 : 4);
    default: break;
    }
    if (!p) return ~0u;
    switch (func) {
    case SETXOFF: { std::lock_guard<std::mutex> lk(p->mu); p->txHeld = true; break; }    // as if XOFF had arrived
    case SETXON: { std::lock_guard<std::mutex> lk(p->mu); p->txHeld = false; break; }
    case SETRTS: setLines(*p, TIOCM_RTS, true); break;
    case CLRRTS: setLines(*p, TIOCM_RTS, false); break;
    case SETDTR: setLines(*p, TIOCM_DTR, true); break;
    case CLRDTR: setLines(*p, TIOCM_DTR, false); break;
    case RESETDEV: break;
    default: return ~0u;
    }
    kick(*p);
    return 0;
}
bool setNotify(Port& p, HWND16 h, int rx, int tx) {
    if (p.fd < 0) return false;
    {
        std::lock_guard<std::mutex> lk(p.mu);
        p.notify = h;
        p.rxTrigger = h ? rx : -1;
        p.txTrigger = h ? tx : -1;
        p.rxArmed = p.txArmed = true;
        p.posted = 0;
    }
    kick(p);
    return true;
}
s16 stateFromGuest(FarPtr p) {
    Dcb d;
    std::memcpy(&d, mem::ptr(p, sizeof d), sizeof d);
    Port* q = openPort(d.id);
    return q ? configure(*q, d) : s16(portFrom(d.id) ? IE_NOPEN : IE_BADID);
}
}  // namespace

// ---- USER ----------------------------------------------------------------------------------------
namespace usercomm {
namespace {
constexpr s16 kBad = -1;

s16 OpenComm(FarPtr namePtr, u16 inQueue, u16 outQueue) {
    std::string n = text::upperStr(mem::str(namePtr, 128));
    size_t start = n.find_first_not_of(' ');
    if (start != std::string::npos) n.erase(0, start);
    bool com = n.compare(0, 3, "COM") == 0, lpt = n.compare(0, 3, "LPT") == 0;
    if ((!com && !lpt) || n.size() < 4 || n[3] < '1' || n[3] > (com ? '9' : '3') || (n.size() > 4 && n[4] != ':' && n[4] != ' '))
        return s16(IE_BADID);
    return openId(u16((lpt ? kLpt : 0) + n[3] - '1'), inQueue, outQueue);
}
s16 CloseComm(s16 cid) {
    Port* p = openPort(u16(cid));
    if (!p) return s16(IE_NOPEN);
    if (p->fd >= 0) drain(*p);
    closePort(*p);
    return 0;
}
s16 SetCommState(FarPtr dcb) { return stateFromGuest(dcb); }
s16 GetCommState(s16 cid, FarPtr dcb) {
    Port* p = openPort(u16(cid));
    if (!p) return s16(IE_NOPEN);
    std::memcpy(mem::ptr(dcb, sizeof(Dcb)), &p->dcb, sizeof(Dcb));
    return 0;
}
s16 GetCommError(s16 cid, FarPtr stat) {
    Port* p = openPort(u16(cid));
    return p ? s16(takeError(*p, stat)) : s16(CE_MODE);
}
s16 ReadComm(s16 cid, FarPtr buf, s16 n) {
    Port* p = openPort(u16(cid));
    if (!p || n <= 0) return 0;
    int got = readPort(*p, mem::ptr(buf, u32(n)), n);
    std::lock_guard<std::mutex> lk(p->mu);
    return s16(p->errors & ~CE_TXFULL ? -got : got);         // negative: look at GetCommError
}
s16 WriteComm(s16 cid, FarPtr buf, s16 n) {
    Port* p = openPort(u16(cid));
    if (!p || n <= 0) return 0;
    int put = writePort(*p, mem::ptr(buf, u32(n)), n);
    return s16(put < n ? -std::max(put, 0) : put);
}
s16 TransmitCommChar(s16 cid, u16 c) { Port* p = openPort(u16(cid)); return p ? sendUrgent(*p, u8(c)) : kBad; }
u32 SetCommEventMask(s16 cid, u16 mask) { Port* p = openPort(u16(cid)); return p ? setMask(u16(cid), *p, mask).v : 0; }
u16 GetCommEventMask(s16 cid, s16 clear) { Port* p = openPort(u16(cid)); return p ? takeEvents(*p, u16(clear)) : 0; }
s16 SetCommBreak(s16 cid) { Port* p = openPort(u16(cid)); return p ? setBreak(*p, true) : kBad; }
s16 ClearCommBreak(s16 cid) { Port* p = openPort(u16(cid)); return p ? setBreak(*p, false) : kBad; }
s16 UngetCommChar(s16 cid, u16 c) {
    Port* p = openPort(u16(cid));
    if (!p) return kBad;
    std::lock_guard<std::mutex> lk(p->mu);
    if (p->unget >= 0) return kBad;
    p->unget = u8(c);
    return 0;
}
s32 EscapeCommFunction(s16 cid, s16 func) { return s32(escapePort(u16(cid), openPort(u16(cid)), u16(func))); }
s16 FlushComm(s16 cid, s16 queue) {
    Port* p = openPort(u16(cid));
    if (!p) return kBad;
    flushPort(*p, queue != 0);
    return 0;
}
u16 EnableCommNotification(s16 cid, u16 hwnd, s16 rx, s16 tx) {
    Port* p = openPort(u16(cid));
    return p && setNotify(*p, hwnd, rx, tx);
}

// "COM1:9600,n,8,1", "COM1: baud=12 parity=e data=7 stop=2": the two forms of the MODE command.
s16 BuildCommDCB(FarPtr def, FarPtr out) {
    std::string s = text::upperStr(mem::str(def, 256));
    size_t i = s.find_first_not_of(' ');
    if (i == std::string::npos) return kBad;
    s.erase(0, i);
    bool com = s.compare(0, 3, "COM") == 0, lpt = s.compare(0, 3, "LPT") == 0;
    if ((!com && !lpt) || s.size() < 4 || s[3] < '1' || s[3] > '9') return kBad;
    Dcb d;
    d.id = u8((lpt ? kLpt : 0) + s[3] - '1');
    s.erase(0, 4);
    if (!s.empty() && s[0] == ':') s.erase(0, 1);
    auto fail = [] { return kBad; };
    std::string baud, parity, data, stop, retry;
    if (s.find('=') != std::string::npos) {
        for (size_t at = 0; at < s.size();) {
            size_t a = s.find_first_not_of(" ,", at);
            if (a == std::string::npos) break;
            size_t b = s.find_first_of(" ,", a);
            if (b == std::string::npos) b = s.size();
            std::string tok = s.substr(a, b - a);
            size_t eq = tok.find('=');
            std::string key = tok.substr(0, eq), val = eq == std::string::npos ? "" : tok.substr(eq + 1);
            if (key == "BAUD") baud = val; else if (key == "PARITY") parity = val; else if (key == "DATA") data = val;
            else if (key == "STOP") stop = val; else if (key == "RETRY") retry = val == "R" ? "P" : val;
            else if (key != "TO" && key != "XON" && key != "ODSR" && key != "OCTS" && key != "DTR" && key != "RTS" && key != "IDSR") return fail();
            at = b;
        }
    } else {
        std::string* field[5] = {&baud, &parity, &data, &stop, &retry};
        size_t at = 0;
        for (std::string* f : field) {
            size_t b = s.find(',', at);
            std::string v = s.substr(at, b == std::string::npos ? b : b - at);
            std::erase(v, ' ');
            *f = v;
            if (b == std::string::npos) { at = s.size(); break; }
            at = b + 1;
        }
        if (at < s.size()) return fail();
    }
    if (lpt) { d.rlsTimeout = d.ctsTimeout = d.dsrTimeout = 0; }
    if (!baud.empty()) {
        static constexpr struct { const char* s; u16 v; } kShort[] = {{"11", 110}, {"15", 150}, {"30", 300}, {"60", 600},
            {"12", 1200}, {"24", 2400}, {"48", 4800}, {"96", 9600}, {"19", 19200}};
        if (baud.find_first_not_of("0123456789") != std::string::npos || baud.size() > 6) return fail();
        unsigned long v = strtoul(baud.c_str(), nullptr, 10);
        for (const auto& k : kShort) if (baud == k.s) v = k.v;
        if (!v || v == 115200 || (v > 65535 && v != 128000 && v != 256000)) return fail();
        d.baud = v == 128000 ? CBR_128000 : v == 256000 ? CBR_256000 : u16(v);
    } else if (com) {
        return fail();
    }
    if (d.baud == 110) d.stopBits = TWOSTOPBITS;
    d.parity = EVENPARITY;                                   // MODE's defaults: even, 7 data bits
    d.byteSize = 7;
    if (!parity.empty()) {
        size_t v = std::string("NOEMS").find(parity[0]);
        if (v == std::string::npos) return fail();
        d.parity = u8(v);
    }
    if (!data.empty()) {
        if (data.size() != 1 || data[0] < '5' || data[0] > '8') return fail();
        d.byteSize = u8(data[0] - '0');
    }
    if (!stop.empty()) {
        if (stop == "1") d.stopBits = ONESTOPBIT;
        else if (stop == "1.5") d.stopBits = ONE5STOPBITS;
        else if (stop == "2") d.stopBits = TWOSTOPBITS;
        else return fail();
    }
    if (retry == "P") d.rlsTimeout = d.ctsTimeout = d.dsrTimeout = INFINITE;
    if (d.parity != NOPARITY) d.flags1 |= Dcb::kParityCheck;
    std::memcpy(mem::ptr(out, sizeof d), &d, sizeof d);
    return 0;
}
}  // namespace
}  // namespace usercomm

void user::registerCommApi(api::ModuleDef& m) {
    using namespace usercomm;
    m.fn(200, "OPENCOMM", &OpenComm);
    m.fn(201, "SETCOMMSTATE", &SetCommState);
    m.fn(202, "GETCOMMSTATE", &GetCommState);
    m.fn(203, "GETCOMMERROR", &GetCommError);
    m.fn(204, "READCOMM", &ReadComm);
    m.fn(205, "WRITECOMM", &WriteComm);
    m.fn(206, "TRANSMITCOMMCHAR", &TransmitCommChar);
    m.fn(207, "CLOSECOMM", &CloseComm);
    m.fn(208, "SETCOMMEVENTMASK", &SetCommEventMask);
    m.fn(209, "GETCOMMEVENTMASK", &GetCommEventMask);
    m.fn(210, "SETCOMMBREAK", &SetCommBreak);
    m.fn(211, "CLEARCOMMBREAK", &ClearCommBreak);
    m.fn(212, "UNGETCOMMCHAR", &UngetCommChar);
    m.fn(213, "BUILDCOMMDCB", &BuildCommDCB);
    m.fn(214, "ESCAPECOMMFUNCTION", &EscapeCommFunction);
    m.fn(215, "FLUSHCOMM", &FlushComm);
    m.fn(245, "ENABLECOMMNOTIFICATION", &EnableCommNotification);
}

// ---- COMM.DRV ------------------------------------------------------------------------------------
namespace {
u16 IniCom(FarPtr dcb) {
    u8 id = mem::rd8(dcb);
    s16 r = openId(id, 1024, 1024);
    if (r < 0) return u16(r);
    return u16(stateFromGuest(dcb));
}
u16 SetCom(FarPtr dcb) { return u16(stateFromGuest(dcb)); }
void SetQue(u16 cid, FarPtr q) {                             // rx address, rx size, tx address, tx size
    Port* p = openPort(cid);
    if (!p || !mem::valid(q, 12)) return;
    std::lock_guard<std::mutex> lk(p->mu);
    if (u16 n = mem::rd16(q + 4)) p->rxSize = n;
    if (u16 n = mem::rd16(q + 10)) p->txSize = n;
}
s16 RecCom(u16 cid) {
    Port* p = openPort(cid);
    if (!p) return -1;
    { std::lock_guard<std::mutex> lk(p->mu); if (p->errors & ~CE_TXFULL) return -1; }
    u8 c;
    return readPort(*p, &c, 1) == 1 ? s16(c) : s16(-2);
}
u16 SndCom(u16 cid, u16 ch) {
    Port* p = openPort(cid);
    u8 c = u8(ch);
    return !p ? CE_MODE : writePort(*p, &c, 1) == 1 ? 0 : CE_TXFULL;
}
u16 Ctx(u16 cid, u16 ch) { Port* p = openPort(cid); return !p ? CE_MODE : sendUrgent(*p, u8(ch)) == 0 ? 0 : CE_TXFULL; }
s16 TrmCom(u16 cid) { return usercomm::CloseComm(s16(cid)); }
u16 StaCom(u16 cid, FarPtr stat) { return u16(usercomm::GetCommError(s16(cid), stat)); }
u32 CExtFcn(u16 cid, u16 f) { return escapePort(cid, openPort(cid), f); }
u16 CFlush(u16 cid, u16 q) { return u16(usercomm::FlushComm(s16(cid), s16(q))); }
u32 CEvt(u16 cid, u16 mask) { return usercomm::SetCommEventMask(s16(cid), mask); }
u16 CEvtGet(u16 cid, u16 mask) { return usercomm::GetCommEventMask(s16(cid), s16(mask)); }
s16 CSetBrk(u16 cid) { return usercomm::SetCommBreak(s16(cid)); }
s16 CClrBrk(u16 cid) { return usercomm::ClearCommBreak(s16(cid)); }
u32 GetDcb(u16 cid) { return openPort(cid) ? (guestBlock(cid) + kDcbOff).v : 0; }
u16 Wep(u16) { return 1; }
void SuspendOpenCommPorts() {}
void ReactivateOpenCommPorts() {}
s16 CommWriteString(u16 cid, FarPtr buf, u16 n) {
    Port* p = openPort(cid);
    return p && n ? s16(std::max(writePort(*p, mem::ptr(buf, n), n), 0)) : s16(0);
}
s16 ReadCommString(u16 cid, FarPtr buf, u16 n) {
    Port* p = openPort(cid);
    return p && n ? s16(readPort(*p, mem::ptr(buf, n), n)) : s16(0);
}
u16 EnableNotification(u16 cid, u16 hwnd, s16 rx, s16 tx) { return usercomm::EnableCommNotification(s16(cid), hwnd, rx, tx); }
}  // namespace

void ext::registerComm() {
    api::ModuleDef& m = api::module("COMM");
    m.fn(1, "INICOM", &IniCom);
    m.fn(2, "SETCOM", &SetCom);
    m.fn(3, "SETQUE", &SetQue);
    m.fn(4, "RECCOM", &RecCom);
    m.fn(5, "SNDCOM", &SndCom);
    m.fn(6, "CTX", &Ctx);
    m.fn(7, "TRMCOM", &TrmCom);
    m.fn(8, "STACOM", &StaCom);
    m.fn(9, "CEXTFCN", &CExtFcn);
    m.fn(10, "CFLUSH", &CFlush);
    m.fn(11, "CEVT", &CEvt);
    m.fn(12, "CEVTGET", &CEvtGet);
    m.fn(13, "CSETBRK", &CSetBrk);
    m.fn(14, "CCLRBRK", &CClrBrk);
    m.fn(15, "GETDCB", &GetDcb);
    m.fn(16, "WEP", &Wep);
    m.fn(17, "SUSPENDOPENCOMMPORTS", &SuspendOpenCommPorts);
    m.fn(18, "REACTIVATEOPENCOMMPORTS", &ReactivateOpenCommPorts);
    m.fn(19, "COMMWRITESTRING", &CommWriteString);
    m.fn(20, "READCOMMSTRING", &ReadCommString);
    m.fn(100, "ENABLENOTIFICATION", &EnableNotification);
    sched::onTaskExit([](Task& t) {
        for (Port& p : g_port) if (p.owner == &t) closePort(p);
        for (Port& p : g_lpt) if (p.owner == &t) closePort(p);
    });
}
