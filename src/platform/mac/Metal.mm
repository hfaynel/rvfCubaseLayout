// macOS : rendu Metal des fenêtres ImGui (voir Metal.h). Compilé avec ARC (-fobjc-arc).
#include "platform/mac/Metal.h"

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/QuartzCore.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <cmath>
#include <string>

#include "imgui.h"
#include <algorithm>
#include "imgui_impl_metal.h"

// Sous-vue de rendu : couche Metal, jamais cible de la souris (hitTest -> nil), suit la taille de sa
// fenêtre SWELL (autoresizing)
@interface RvfMetalView : NSView
@end

@implementation RvfMetalView
- (BOOL)wantsUpdateLayer { return YES; }
- (CALayer*)makeBackingLayer
{
    CAMetalLayer* l = [CAMetalLayer layer];
    l.pixelFormat = MTLPixelFormatBGRA8Unorm;
    l.framebufferOnly = YES;
    l.opaque = YES;
    l.displaySyncEnabled = NO;        // comme Present(0) sous Windows : jamais d'attente de la synchro verticale
    l.maximumDrawableCount = 3;
    l.allowsNextDrawableTimeout = YES;
    return l;
}
- (NSView*)hitTest:(NSPoint)point { (void)point; return nil; }
- (BOOL)acceptsFirstResponder { return NO; }
- (BOOL)isOpaque { return YES; }
@end

namespace rvf::metal {

namespace {
id<MTLDevice>       g_device = nil;
id<MTLCommandQueue> g_queue  = nil;

CAMetalLayer* LayerOf(void* v) { return v ? (CAMetalLayer*)((__bridge RvfMetalView*)v).layer : nil; }
}

bool Init()
{
    if (g_device) return true;
    g_device = MTLCreateSystemDefaultDevice();
    if (!g_device) return false;
    g_queue = [g_device newCommandQueue];
    return g_queue != nil;
}

void Shutdown()
{
    g_queue = nil;
    g_device = nil;
}

bool ImGuiInit() { return g_device && ImGui_ImplMetal_Init(g_device); }
void ImGuiShutdown() { ImGui_ImplMetal_Shutdown(); }
void ImGuiInvalidate() { ImGui_ImplMetal_DestroyDeviceObjects(); }   // recréés (police comprise) au NewFrame

float BackingScale(HWND hwnd)
{
    NSView* v = (__bridge NSView*)hwnd;
    NSWindow* w = [v isKindOfClass:[NSView class]] ? [v window] : nil;
    const CGFloat s = w ? [w backingScaleFactor] : [[NSScreen mainScreen] backingScaleFactor];
    return s > 0 ? (float)s : 1.f;
}

void CursorInView(HWND hwnd, float* x, float* y)
{
    NSView* v = (__bridge NSView*)hwnd;
    NSWindow* w = [v isKindOfClass:[NSView class]] ? [v window] : nil;
    if (!w) { *x = *y = -1.f; return; }
    const NSPoint inWindow = [w convertPointFromScreen:[NSEvent mouseLocation]];
    NSPoint p = [v convertPoint:inWindow fromView:nil];
    if (![v isFlipped]) p.y = [v bounds].size.height - p.y;   // origine en haut, comme ImGui
    *x = (float)p.x;
    *y = (float)p.y;
}

bool Surface::Create(HWND hwnd)
{
    Destroy();
    NSView* host = (__bridge NSView*)hwnd;
    if (![host isKindOfClass:[NSView class]] || !g_device) return false;
    RvfMetalView* v = [[RvfMetalView alloc] initWithFrame:[host bounds]];
    v.wantsLayer = YES;
    v.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    LayerOf((__bridge void*)v).device = g_device;
    [host addSubview:v positioned:NSWindowAbove relativeTo:nil];
    view = (__bridge_retained void*)v;
    const NSRect b = [host bounds];
    Resize((UINT)std::max(1.0, b.size.width), (UINT)std::max(1.0, b.size.height));
    return true;
}

void Surface::Resize(UINT w, UINT h)
{
    if (!view) return;
    RvfMetalView* v = (__bridge RvfMetalView*)view;
    NSView* host = [v superview];
    if (host) [v setFrame:[host bounds]];   // la fenêtre a pu changer de taille avant nous
    width = w < 1 ? 1 : w;
    height = h < 1 ? 1 : h;
    backing = BackingScale((__bridge HWND)host);
    CAMetalLayer* l = LayerOf(view);
    l.contentsScale = backing;
    l.drawableSize = CGSizeMake(width * backing, height * backing);
    // Masque retourné selon la hauteur : refait à la nouvelle taille
    if (!holes.empty())
    {
        const std::vector<RECT> h = holes, s = solids;
        SetHoles(h.data(), (int)h.size(), s.data(), (int)s.size());
    }
}

void Surface::Destroy()
{
    drawable = nullptr;
    if (pass) { CFBridgingRelease(pass); pass = nullptr; }
    if (view)
    {
        RvfMetalView* v = (__bridge_transfer RvfMetalView*)view;
        [v removeFromSuperview];
        view = nullptr;
    }
}

bool Surface::BeginFrame()
{
    if (!view) return false;
    CAMetalLayer* l = LayerOf(view);
    // Taille de la fenêtre changée sans WM_SIZE (dockers) : couche ajustée
    NSView* host = [(__bridge RvfMetalView*)view superview];
    if (host)
    {
        const NSRect b = [host bounds];
        const UINT w = (UINT)std::max(1.0, b.size.width), h = (UINT)std::max(1.0, b.size.height);
        if (w != width || h != height || BackingScale((__bridge HWND)host) != backing) Resize(w, h);
    }
    id<CAMetalDrawable> d = [l nextDrawable];
    if (!d) return false;
    MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
    rpd.colorAttachments[0].texture = d.texture;
    rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
    rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
    if (pass) CFBridgingRelease(pass);
    pass = (__bridge_retained void*)rpd;
    drawable = (__bridge_retained void*)d;
    ImGui_ImplMetal_NewFrame(rpd);
    return true;
}

void Surface::EndFrame(ImDrawData* data, const float clear[4])
{
    if (!drawable || !pass) return;
    id<CAMetalDrawable> d = (__bridge_transfer id<CAMetalDrawable>)drawable;
    drawable = nullptr;
    MTLRenderPassDescriptor* rpd = (__bridge MTLRenderPassDescriptor*)pass;
    rpd.colorAttachments[0].clearColor = MTLClearColorMake(clear[0], clear[1], clear[2], clear[3]);
    id<MTLCommandBuffer> cb = [g_queue commandBuffer];
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rpd];
    if (data) ImGui_ImplMetal_RenderDrawData(data, cb, enc);
    [enc endEncoding];
    [cb presentDrawable:d];
    [cb commit];
}

void Surface::SetHoles(const RECT* holes_in, int nHoles, const RECT* solids_in, int nSolids)
{
    if (!view) return;
    holes.assign(holes_in, holes_in + std::max(0, nHoles));
    CAMetalLayer* l = LayerOf(view);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];   // pas d'animation implicite du masque
    if (nHoles <= 0)
    {
        l.mask = nil;
        l.opaque = YES;
    }
    else
    {
        // Couche en y vers le haut (vue non retournée) : les rectangles clients (y vers le bas) sont retournés.
        // Règle pair-impair : les trous (disjoints) sont retirés du rectangle plein.
        const CGRect b = l.bounds;
        auto toLayer = [&](const RECT& r) {
            return CGRectMake(r.left, b.size.height - r.bottom, r.right - r.left, r.bottom - r.top);
        };
        CGMutablePathRef path = CGPathCreateMutable();
        CGPathAddRect(path, nullptr, b);
        for (int i = 0; i < nHoles; ++i) CGPathAddRect(path, nullptr, CGRectIntersection(toLayer(holes_in[i]), b));
        CAShapeLayer* m = [CAShapeLayer layer];
        m.frame = b;
        m.path = path;
        m.fillRule = kCAFillRuleEvenOdd;
        m.fillColor = [NSColor blackColor].CGColor;
        CGPathRelease(path);
        for (int i = 0; i < nSolids; ++i)   // menus, info-bulles par-dessus un trou
        {
            CALayer* s = [CALayer layer];
            s.frame = toLayer(solids_in[i]);
            s.backgroundColor = [NSColor blackColor].CGColor;
            [m addSublayer:s];
        }
        l.opaque = NO;
        l.mask = m;
    }
    [CATransaction commit];
}

namespace {
// hitTest: de la sous-classe : demande WM_NCHITTEST à la fenêtre (point écran de SWELL, y vers le haut)
NSView* PassThroughHitTest(NSView* self, SEL _cmd, NSPoint point)
{
    struct objc_super sup = { self, class_getSuperclass(object_getClass(self)) };
    NSView* hit = ((NSView* (*)(struct objc_super*, SEL, NSPoint))objc_msgSendSuper)(&sup, _cmd, point);
    if (!hit || !self.window) return hit;
    const NSPoint inWindow = [[self superview] convertPoint:point toView:nil];
    const NSPoint scr = [self.window convertPointToScreen:inWindow];
    const LRESULT ht = SendMessage((__bridge HWND)self, WM_NCHITTEST, 0,
                                   MAKELPARAM((int)std::floor(scr.x + 0.5), (int)std::floor(scr.y + 0.5)));
    return ht == HTTRANSPARENT ? nil : hit;
}
}

void EnablePassThrough(HWND hwnd)
{
    NSView* v = (__bridge NSView*)hwnd;
    if (![v isKindOfClass:[NSView class]]) return;
    Class base = object_getClass(v);
    const std::string name = std::string("RvfPassThrough_") + class_getName(base);
    if (std::strncmp(class_getName(base), "RvfPassThrough_", 15) == 0) return;   // déjà fait
    Class sub = objc_getClass(name.c_str());
    if (!sub)
    {
        sub = objc_allocateClassPair(base, name.c_str(), 0);
        if (!sub) return;
        class_addMethod(sub, @selector(hitTest:), (IMP)PassThroughHitTest, "@@:{CGPoint=dd}");
        objc_registerClassPair(sub);
    }
    object_setClass(v, sub);
    // Dialogue SWELL sans ressource = vue opaque : Cocoa ne montrerait pas l'arrange de REAPER dessous,
    // même dans les trous du masque
    if ([v respondsToSelector:@selector(setOpaque:)])
        ((void (*)(id, SEL, bool))objc_msgSend)(v, @selector(setOpaque:), false);
}

} // namespace rvf::metal
