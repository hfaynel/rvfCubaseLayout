// Test macOS seulement : extension REAPER qui photographie les fenêtres de REAPER (les siennes : aucune
// permission « Enregistrement de l'écran »). Quand le test le demande (<ressources>/shot_request), ou toutes les 10 s
// (progress.png, utile si le test se bloque). Compilée par run_tests_mac.sh, jamais livrée.
#import <Cocoa/Cocoa.h>
#include <dlfcn.h>
#import <objc/runtime.h>
#include "reaper_plugin.h"

static reaper_plugin_info_t* g_rec;
static NSString* g_dir;

static void Shot(NSString* path)
{
    using Fn = CGImageRef (*)(CGRect, uint32_t, uint32_t, uint32_t);   // retirée du SDK récent, toujours dans le système
    static Fn fn = (Fn)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    if (!fn) return;
    int k = 0;
    for (NSWindow* w in [NSApp windows])
    {
        if (![w isVisible] || [w frame].size.width < 60) continue;
        CGImageRef img = fn(CGRectNull, 1 << 3, (uint32_t)[w windowNumber], 1);   // cette fenêtre, sans son ombre
        if (!img) continue;
        NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
        NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        [png writeToFile:[NSString stringWithFormat:@"%@_%d.png", path, k++] atomically:YES];
        CGImageRelease(img);
        NSLog(@"rvf shot %d: %@", k, [w title]);
    }
}

// Boîtes de dialogue, seulement tant que <ressources>/pick_file existe : les boîtes de fichiers répondent le chemin
// écrit dedans, et le bouton par défaut des messages est cliqué (« No » pour montrer un fichier dans le Finder).
static NSString* Picked() { return [NSString stringWithContentsOfFile:[g_dir stringByAppendingString:@"/pick_file"] encoding:NSUTF8StringEncoding error:nil]; }

static void Swap(Class c, SEL sel, id (^make)(IMP old))
{
    Method m = class_getInstanceMethod(c, sel);
    if (!m) return;
    IMP neu = imp_implementationWithBlock(make(method_getImplementation(m)));
    if (!class_addMethod(c, sel, neu, method_getTypeEncoding(m))) method_setImplementation(m, neu);
}

static void HookFileDialogs()
{
    Swap([NSSavePanel class], @selector(runModalForDirectory:file:), ^id(IMP old) {
        return [^NSInteger(id me, NSString* d, NSString* f) { return Picked() ? 1 : ((NSInteger(*)(id, SEL, id, id))old)(me, @selector(runModalForDirectory:file:), d, f); } copy]; });
    Swap([NSOpenPanel class], @selector(runModalForDirectory:file:types:), ^id(IMP old) {
        return [^NSInteger(id me, NSString* d, NSString* f, NSArray* t) { return Picked() ? 1 : ((NSInteger(*)(id, SEL, id, id, id))old)(me, @selector(runModalForDirectory:file:types:), d, f, t); } copy]; });
    Swap([NSSavePanel class], @selector(filename), ^id(IMP old) {
        return [^NSString*(id me) { NSString* p = Picked(); return p ? p : ((NSString*(*)(id, SEL))old)(me, @selector(filename)); } copy]; });
    Swap([NSOpenPanel class], @selector(filenames), ^id(IMP old) {
        return [^NSArray*(id me) { NSString* p = Picked(); return p ? @[ p ] : ((NSArray*(*)(id, SEL))old)(me, @selector(filenames)); } copy]; });
}

static void Collect(NSView* v, NSMutableArray* buttons, NSMutableString* text)
{
    if ([v isKindOfClass:[NSButton class]]) [buttons addObject:v];
    else if ([v isKindOfClass:[NSTextField class]]) [text appendFormat:@"%@ ", [(NSTextField*)v stringValue]];
    for (NSView* s in [v subviews]) Collect(s, buttons, text);
}

static void AnswerDialogs()
{
    NSWindow* w = [NSApp modalWindow];
    if (!w || !Picked()) return;
    NSMutableArray* buttons = [NSMutableArray array];
    NSMutableString* text = [NSMutableString string];
    Collect([w contentView], buttons, text);
    NSButton* hit = nil;
    for (NSButton* b in buttons)
    {
        if ([[b keyEquivalent] isEqualToString:@"\r"] && !hit) hit = b;
        if ([text containsString:@"Finder"] && [[b title] isEqualToString:@"No"]) { hit = b; break; }
    }
    if (!hit) return;
    NSFileHandle* log = [NSFileHandle fileHandleForWritingAtPath:[g_dir stringByAppendingString:@"/dialogs.txt"]];
    if (!log) { [@"" writeToFile:[g_dir stringByAppendingString:@"/dialogs.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil]; log = [NSFileHandle fileHandleForWritingAtPath:[g_dir stringByAppendingString:@"/dialogs.txt"]]; }
    [log seekToEndOfFile];
    [log writeData:[[NSString stringWithFormat:@"%@\n=> %@\n\n", text, [hit title]] dataUsingEncoding:NSUTF8StringEncoding]];
    [hit performClick:nil];
}

// Curseur demandé par nos vues au-dessus de l'arrange de REAPER, écrit en PNG (<ressources>/cursor_request)
static void CursorShot(NSString* path)
{
    using GetFn = void* (*)(const char*);
    SEL sel = NSSelectorFromString(@"swellGetAPPAPIFunc");
    id app = [NSApp delegate];
    GetFn get = [app respondsToSelector:sel] ? ((GetFn (*)(id, SEL))[app methodForSelector:sel])(app, sel) : nullptr;
    if (!get) return;
    auto item = (HWND (*)(HWND, int))get("GetDlgItem");
    auto send = (LRESULT (*)(HWND, UINT, WPARAM, LPARAM))get("SendMessage");
    HWND arrange = item ? item(g_rec->hwnd_main, 1000) : nullptr;
    if (!arrange || !send) return;
    [[NSCursor arrowCursor] set];
    send(arrange, WM_SETCURSOR, (WPARAM)arrange, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
    NSCursor* c = [NSCursor currentCursor];
    NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:[[c image] TIFFRepresentation]];
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[path stringByAppendingString:@".png"] atomically:YES];
}

static void Timer()
{
    NSString* curPath = [g_dir stringByAppendingString:@"/cursor_request"];
    if (NSString* req = [NSString stringWithContentsOfFile:curPath encoding:NSUTF8StringEncoding error:nil]; [req length])
    {
        [[NSFileManager defaultManager] removeItemAtPath:curPath error:nil];
        CursorShot([NSString stringWithFormat:@"%@/%@", g_dir, req]);
    }
    static bool done = false;
    static NSTimeInterval last = [NSDate timeIntervalSinceReferenceDate];
    const NSTimeInterval now = [NSDate timeIntervalSinceReferenceDate];
    if (!done && [[NSFileManager defaultManager] fileExistsAtPath:[g_dir stringByAppendingString:@"/ready_for_screenshot"]])
    {
        done = true;
        Shot([g_dir stringByAppendingString:@"/screenshot"]);
    }
    NSString* reqPath = [g_dir stringByAppendingString:@"/shot_request"];
    if (NSString* req = [NSString stringWithContentsOfFile:reqPath encoding:NSUTF8StringEncoding error:nil]; [req length])
    {
        [[NSFileManager defaultManager] removeItemAtPath:reqPath error:nil];
        Shot([NSString stringWithFormat:@"%@/%@", g_dir, req]);
    }
    if (now - last > 10) { last = now; Shot([g_dir stringByAppendingString:@"/progress"]); }
}

extern "C" __attribute__((visibility("default"))) int ReaperPluginEntry(void*, reaper_plugin_info_t* rec)
{
    if (!rec) { if (g_rec) g_rec->Register("-timer", (void*)&Timer); return 0; }
    auto res = (const char* (*)())rec->GetFunc("GetResourcePath");
    if (!res) return 0;
    g_rec = rec;
    g_dir = [[NSString alloc] initWithUTF8String:res()];
    rec->Register("timer", (void*)&Timer);
    HookFileDialogs();
    NSTimer* t = [NSTimer timerWithTimeInterval:0.3 repeats:YES block:^(NSTimer*) { AnswerDialogs(); }];
    [[NSRunLoop mainRunLoop] addTimer:t forMode:NSRunLoopCommonModes];
    [[NSRunLoop mainRunLoop] addTimer:t forMode:NSModalPanelRunLoopMode];
    return 1;
}
