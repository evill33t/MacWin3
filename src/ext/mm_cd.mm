// Audio CDs. macOS mounts them as a volume of type "cddafs" with one AIFF file per track, and the table of
// contents in .TOC.plist. For CDs that exist as files only, MACWIN3_CD=<folder> names a folder whose sound
// files, in the order of their names, are taken for the tracks.
#include "platform/mac/cocoa.h"

#include <AudioToolbox/AudioToolbox.h>
#include <sys/mount.h>

#include <algorithm>
#include <mutex>

#include "ext/mm_host.h"

namespace mm {
namespace {
constexpr u32 kFramesPerSector = 588;              // sample frames in 1/75 s

struct AudioFile {
    ExtAudioFileRef f = nullptr;
    explicit AudioFile(const std::string& path) {
        NSURL* url = [NSURL fileURLWithPath:@(path.c_str())];
        if (!url || ExtAudioFileOpenURL((__bridge CFURLRef)url, &f)) { f = nullptr; return; }
        AudioStreamBasicDescription d = {};
        d.mSampleRate = 44100;
        d.mFormatID = kAudioFormatLinearPCM;
        d.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        d.mChannelsPerFrame = 2;
        d.mBitsPerChannel = 16;
        d.mFramesPerPacket = 1;
        d.mBytesPerFrame = d.mBytesPerPacket = 4;
        UInt32 size = sizeof native;
        if (ExtAudioFileGetProperty(f, kExtAudioFileProperty_FileDataFormat, &size, &native) ||
            ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof d, &d)) {
            ExtAudioFileDispose(f);
            f = nullptr;
        }
    }
    ~AudioFile() { if (f) ExtAudioFileDispose(f); }
    AudioFile(const AudioFile&) = delete;
    u32 sectors() const {
        SInt64 n = 0;
        UInt32 size = sizeof n;
        if (!f || ExtAudioFileGetProperty(f, kExtAudioFileProperty_FileLengthFrames, &size, &n) || native.mSampleRate <= 0) return 0;
        return u32(double(n) * 44100.0 / native.mSampleRate / kFramesPerSector);
    }
    AudioStreamBasicDescription native = {};
};

std::string mountedCd() {
    struct statfs* list = nullptr;
    const int n = getmntinfo_r_np(&list, MNT_NOWAIT);
    std::string r;
    for (int i = 0; i < n && r.empty(); i++) if (!strcmp(list[i].f_fstypename, "cddafs")) r = list[i].f_mntonname;
    free(list);
    return r;
}
std::string source() {
    if (const char* e = getenv("MACWIN3_CD"); e && *e) return e;
    return mountedCd();
}

std::optional<CdDisc> load(const std::string& volume) {
    @autoreleasepool {
        CdDisc d;
        d.volume = volume;
        NSString* dir = @(volume.c_str());
        NSArray<NSString*>* names = [[NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:nil]
            sortedArrayUsingSelector:@selector(localizedStandardCompare:)];
        NSSet* kinds = [NSSet setWithArray:@[@"aiff", @"aif", @"aifc", @"wav", @"m4a", @"mp3", @"flac", @"caf"]];
        for (NSString* n in names) {
            if ([n hasPrefix:@"."] || ![kinds containsObject:n.pathExtension.lowercaseString]) continue;
            CdTrack t;
            t.path = [dir stringByAppendingPathComponent:n].fileSystemRepresentation;
            t.frames = AudioFile(t.path).sectors();
            t.start = d.length;
            if (!t.frames || d.tracks.size() >= 99) continue;
            d.length += t.frames;
            d.tracks.push_back(t);
        }
        // The real positions include gaps and data tracks.
        NSDictionary* toc = [NSDictionary dictionaryWithContentsOfURL:[NSURL fileURLWithPath:[dir stringByAppendingPathComponent:@".TOC.plist"]] error:nil];
        std::vector<u32> starts;
        u32 leadOut = 0;
        for (NSDictionary* session in toc[@"Sessions"]) {
            for (NSDictionary* t in session[@"Track Array"]) if (![t[@"Data"] boolValue]) starts.push_back([t[@"Start Block"] unsignedIntValue]);
            leadOut = std::max(leadOut, [session[@"Leadout Block"] unsignedIntValue]);
        }
        std::sort(starts.begin(), starts.end());
        if (starts.size() == d.tracks.size() && !starts.empty() && leadOut > starts.back()) {
            for (size_t i = 0; i < starts.size(); i++) d.tracks[i].start = starts[i] - starts[0];
            d.length = leadOut - starts[0];
        }
        if (d.tracks.empty()) return {};
        return d;
    }
}
}  // namespace

std::optional<CdDisc> findAudioCd() {
    // Programs ask often, and reading the contents takes time: look only when another disc is there.
    static std::mutex mu;
    static std::string last;
    static std::optional<CdDisc> disc;
    static Clock::time_point asked;
    std::lock_guard<std::mutex> lk(mu);
    const auto now = Clock::now();
    if (asked != Clock::time_point() && now - asked < std::chrono::seconds(1)) return disc;
    asked = now;
    const std::string v = source();
    if (v != last || (!disc && !v.empty())) disc = v.empty() ? std::nullopt : load(v);
    last = v;
    return disc;
}

std::vector<u8> readCdAudio(const CdTrack& t, u32 fromFrame, u32 frames) {
    std::vector<u8> out;
    AudioFile a(t.path);
    if (!a.f || fromFrame >= t.frames) return out;
    if (ExtAudioFileSeek(a.f, SInt64(double(fromFrame) * kFramesPerSector * a.native.mSampleRate / 44100.0))) return out;
    u32 want = std::min(frames, t.frames - fromFrame) * kFramesPerSector, have = 0;
    out.resize(size_t(want) * 4);
    while (have < want) {
        AudioBufferList b;
        b.mNumberBuffers = 1;
        b.mBuffers[0] = {2, (want - have) * 4, out.data() + size_t(have) * 4};
        UInt32 n = want - have;
        if (ExtAudioFileRead(a.f, &n, &b) || !n) break;
        have += n;
    }
    // A track that ends within a sector is filled up with silence.
    if (have < want && want - have > kFramesPerSector) out.resize(size_t(have) * 4);
    return out;
}

void ejectCd(const CdDisc& d) {
    if (d.volume != mountedCd()) return;
    NSURL* url = [NSURL fileURLWithPath:@(d.volume.c_str())];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        [NSWorkspace.sharedWorkspace unmountAndEjectDeviceAtURL:url error:nil];
    });
}
}  // namespace mm
