#include "app/QuickLookView.hpp"

#import <Cocoa/Cocoa.h>
#import <Quartz/Quartz.h>

namespace pictureviewer {

QuickLookView::QuickLookView(QWidget *parent)
    : QWidget(parent)
{
    // Vlastní NSView jen pro tento widget, předky nativními nedělat.
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);

    // Po kliknutí si náhled vezme klávesnici; před zpracováním klávesy ji vrátit
    // oknu (šipky, D, Delete patří aplikaci).
    m_keyMonitor = [[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                          handler:^NSEvent *(NSEvent *event) {
        NSResponder *responder = event.window.firstResponder;
        NSView *preview = static_cast<NSView *>(m_preview);
        if (preview != nil && [responder isKindOfClass:[NSView class]]
            && [static_cast<NSView *>(responder) isDescendantOf:preview]) {
            [event.window makeFirstResponder:event.window.contentView];
        }
        return event;
    }] retain];
}

QuickLookView::~QuickLookView()
{
    [NSEvent removeMonitor:static_cast<id>(m_keyMonitor)];
    [static_cast<id>(m_keyMonitor) release];
    if (m_preview != nullptr) {
        QLPreviewView *preview = static_cast<QLPreviewView *>(m_preview);
        [preview close];
        [preview removeFromSuperview];
        [preview release];
    }
}

void QuickLookView::setFile(const QString &path)
{
    if (m_preview == nullptr) {
        NSView *host = reinterpret_cast<NSView *>(winId());
        QLPreviewView *preview = [[QLPreviewView alloc] initWithFrame:host.bounds
                                                                style:QLPreviewViewStyleNormal];
        preview.shouldCloseWithWindow = NO;
        preview.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [host addSubview:preview];
        m_preview = preview;
    }
    static_cast<QLPreviewView *>(m_preview).previewItem = [NSURL fileURLWithPath:path.toNSString()];
}

void QuickLookView::clear()
{
    if (m_preview != nullptr) {
        // Zruší i rozpracované načítání a uvolní soubor.
        static_cast<QLPreviewView *>(m_preview).previewItem = nil;
    }
}

} // namespace pictureviewer
