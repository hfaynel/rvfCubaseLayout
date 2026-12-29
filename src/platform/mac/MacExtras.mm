// macOS : lancement de programmes, curseurs des outils, pipette, Finder (voir MacExtras.h, docs/MAC.md). Compilé avec ARC.
#include "platform/mac/MacExtras.h"

#import <Cocoa/Cocoa.h>
#import <CoreText/CoreText.h>
#include <crt_externs.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace rvf::mac {

int RunProcess(const std::vector<std::string>& args, const std::function<bool()>& tick)
{
    if (args.empty()) return -1;
    std::vector<char*> argv;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    // Une application lancée par le Finder n'a pas de langue : sans UTF-8, bsdtar abîme les noms accentués.
    // COPYFILE_DISABLE : pas de fichiers « ._nom » (métadonnées du Mac) dans l'archive.
    std::vector<char*> env;
    for (char** e = *_NSGetEnviron(); e && *e; ++e)
        if (std::strncmp(*e, "LC_", 3) != 0 && std::strncmp(*e, "LANG=", 5) != 0) env.push_back(*e);
    char lang[] = "LC_ALL=en_US.UTF-8", copyfile[] = "COPYFILE_DISABLE=1";
    env.push_back(lang);
    env.push_back(copyfile);
    env.push_back(nullptr);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    for (int fd = 0; fd < 3; ++fd) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", fd ? O_WRONLY : O_RDONLY, 0);
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_CLOEXEC_DEFAULT);   // n'hérite d'aucun fichier ouvert par REAPER
    pid_t pid = 0;
    const int err = posix_spawn(&pid, argv[0], &fa, &at, argv.data(), env.data());
    posix_spawnattr_destroy(&at);
    posix_spawn_file_actions_destroy(&fa);
    if (err != 0) return -1;

    int status = 0;
    for (int ms = 0;; ms += 20)
    {
        const pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) return -1;
        if (ms % 200 == 0 && tick && !tick())
        {
            kill(pid, SIGKILL);   // ce processus vient d'être lancé ici et n'est pas encore attendu : pid sûr
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            return 1;
        }
        usleep(20 * 1000);
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

HCURSOR GlyphCursor(const void* font, size_t fontSize, unsigned cp, int size, float hx, float hy)
{
    if (!cp || cp > 0xFFFF || size <= 0) return nullptr;
    const int px = size * 2;   // Retina
    const int pad = std::max(2, px / 12);
    CGDataProviderRef data = CGDataProviderCreateWithData(nullptr, font, fontSize, nullptr);   // données statiques
    CGFontRef cg = data ? CGFontCreateWithDataProvider(data) : nullptr;
    CGDataProviderRelease(data);
    if (!cg) return nullptr;
    CTFontRef ct = CTFontCreateWithGraphicsFont(cg, px - 2 * pad, nullptr, nullptr);
    CGFontRelease(cg);
    const UniChar ch = (UniChar)cp;
    CGGlyph glyph = 0;
    if (!ct || !CTFontGetGlyphsForCharacters(ct, &ch, &glyph, 1) || !glyph) { if (ct) CFRelease(ct); return nullptr; }

    // Couverture du glyphe, centré sur sa boîte
    std::vector<uint8_t> a((size_t)px * px, 0);
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    CGContextRef c = CGBitmapContextCreate(a.data(), px, px, 8, px, gray, kCGImageAlphaNone);
    CGColorSpaceRelease(gray);
    if (!c) { CFRelease(ct); return nullptr; }
    const CGRect box = CTFontGetBoundingRectsForGlyphs(ct, kCTFontOrientationHorizontal, &glyph, nullptr, 1);
    const CGPoint at = CGPointMake((px - box.size.width) * 0.5 - box.origin.x, (px - box.size.height) * 0.5 - box.origin.y);
    CGContextSetGrayFillColor(c, 1.0, 1.0);
    CTFontDrawGlyphs(ct, &glyph, &at, 1, c);
    CGContextRelease(c);
    CFRelease(ct);

    // Contour noir = couverture dilatée ; couleur prémultipliée (blanc * couverture), comme sous Windows
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:px pixelsHigh:px bitsPerSample:8
                                                               samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:px * 4 bitsPerPixel:32];
    uint8_t* out = [rep bitmapData];
    if (!out) return nullptr;
    const int r = std::max(1, px / 24);
    for (int y = 0; y < px; ++y)
        for (int x = 0; x < px; ++x)
        {
            const uint8_t g = a[(size_t)y * px + x];
            uint8_t o = g;
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx)
                {
                    const int xx = x + dx, yy = y + dy;
                    if (xx >= 0 && yy >= 0 && xx < px && yy < px && dx * dx + dy * dy <= r * r + r) o = std::max(o, a[(size_t)yy * px + xx]);
                }
            uint8_t* p = out + ((size_t)y * px + x) * 4;
            p[0] = p[1] = p[2] = g;
            p[3] = o;
        }
    [rep setSize:NSMakeSize(size, size)];
    NSImage* img = [[NSImage alloc] initWithSize:NSMakeSize(size, size)];
    [img addRepresentation:rep];
    NSCursor* cur = [[NSCursor alloc] initWithImage:img hotSpot:NSMakePoint(std::clamp(hx, 0.f, 1.f) * size, std::clamp(hy, 0.f, 1.f) * size)];
    return (HCURSOR)CFBridgingRetain(cur);
}

void FreeCursor(HCURSOR c) { if (c) CFRelease((CFTypeRef)c); }

void SampleScreenColor(std::function<void(bool, int, int, int)> done)
{
    static NSColorSampler* sampler = nil;
    if (!sampler) sampler = [[NSColorSampler alloc] init];
    [sampler showSamplerWithSelectionHandler:^(NSColor* color) {
        NSColor* c = [color colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
        if (!c) { done(false, 0, 0, 0); return; }
        auto v = [](CGFloat f) { return (int)std::lround(std::clamp((double)f, 0.0, 1.0) * 255.0); };
        done(true, v(c.redComponent), v(c.greenComponent), v(c.blueComponent));
    }];
}

void RevealInFinder(const std::string& path)
{
    NSString* p = [NSString stringWithUTF8String:path.c_str()];
    if (p) [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:p] ]];
}

} // namespace rvf::mac
