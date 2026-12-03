#include "app/WebPreviewView.hpp"

#include <QGuiApplication>
#include <QPointer>

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

namespace pictureviewer {

struct WebPreviewCallbacks
{
    static bool allows(WebPreviewView *view, WKNavigationAction *action)
    {
        NSURL *url = action.request.URL;
        if (action.targetFrame == nil) {
            return false;   // nové okno
        }
        if (!action.targetFrame.mainFrame) {
            return url.fileURL || [url.scheme isEqualToString:@"about"];
        }
        // Hlavní rámec smí jen na zobrazený soubor (včetně kotev v něm) —
        // žádné odkazy ani přesměrování přes <meta refresh>.
        NSURL *shown = [NSURL fileURLWithPath:view->m_path.toNSString()];
        return url.fileURL && [url.path isEqualToString:shown.path];
    }

    static void finished(WebPreviewView *view, WKNavigation *navigation)
    {
        if (navigation != view->m_navigation) {
            return;
        }
        view->m_loading = false;
        [static_cast<NSView *>(view->m_label) setHidden:YES];
        emit view->loaded();
    }

    static void failed(WebPreviewView *view, WKNavigation *navigation)
    {
        if (view->m_loading && (navigation == nil || navigation == view->m_navigation)) {
            const QString path = view->m_path;
            view->clear();
            emit view->failed(path);
        }
    }
};

} // namespace pictureviewer

using pictureviewer::WebPreviewCallbacks;
using pictureviewer::WebPreviewView;

// Klávesy patří hlavnímu oknu (šipky, mazání, přesun): zobrazení si nesmí vzít
// fokus ani po kliknutí. Bez kontextové nabídky a bez přijímání přetažených
// souborů.
@interface PVPreviewWebView : WKWebView
@end

@implementation PVPreviewWebView
- (BOOL)acceptsFirstResponder { return NO; }
- (BOOL)becomeFirstResponder { return NO; }
- (void)willOpenMenu:(NSMenu *)menu withEvent:(NSEvent *)event { [menu removeAllItems]; }
- (void)registerForDraggedTypes:(NSArray<NSPasteboardType> *)types {}
@end

@interface PVPreviewDelegate : NSObject <WKNavigationDelegate>
@property(nonatomic, assign) WebPreviewView *view;
@end

@implementation PVPreviewDelegate
- (void)webView:(WKWebView *)web
    decidePolicyForNavigationAction:(WKNavigationAction *)action
                    decisionHandler:(void (^)(WKNavigationActionPolicy))decide
{
    decide(WebPreviewCallbacks::allows(self.view, action) ? WKNavigationActionPolicyAllow
                                                          : WKNavigationActionPolicyCancel);
}
- (void)webView:(WKWebView *)web didFinishNavigation:(WKNavigation *)navigation
{
    WebPreviewCallbacks::finished(self.view, navigation);
}
- (void)webView:(WKWebView *)web
    didFailProvisionalNavigation:(WKNavigation *)navigation
                       withError:(NSError *)error
{
    WebPreviewCallbacks::failed(self.view, navigation);
}
- (void)webView:(WKWebView *)web didFailNavigation:(WKNavigation *)navigation withError:(NSError *)error
{
    WebPreviewCallbacks::failed(self.view, navigation);
}
- (void)webViewWebContentProcessDidTerminate:(WKWebView *)web
{
    WebPreviewCallbacks::failed(self.view, nil);
}
@end

namespace pictureviewer {

namespace {

WKContentRuleList *g_blockNetwork = nil;

NSString *const kBlockNetworkRules =
    @"[{\"trigger\":{\"url-filter\":\"^https?:\"},\"action\":{\"type\":\"block\"}},"
     "{\"trigger\":{\"url-filter\":\"^wss?:\"},\"action\":{\"type\":\"block\"}},"
     "{\"trigger\":{\"url-filter\":\"^ftp:\"},\"action\":{\"type\":\"block\"}}]";

} // namespace

WebPreviewView::WebPreviewView(QWidget *parent)
    : QWidget(parent)
{
    // Vlastní NSView jen pro tento widget, předky nativními nedělat.
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);

    PVPreviewDelegate *delegate = [[PVPreviewDelegate alloc] init];
    delegate.view = this;
    m_delegate = delegate;
}

WebPreviewView::~WebPreviewView()
{
    discard();
    [static_cast<PVPreviewDelegate *>(m_delegate) release];
}

bool WebPreviewView::isAvailable()
{
    return QGuiApplication::platformName() == QLatin1String("cocoa");
}

void WebPreviewView::setFile(const QString &path, const QByteArray &utf8)
{
    clear();
    m_path = path;
    m_utf8 = utf8;
    m_loading = true;

    if (g_blockNetwork != nil) {
        startLoad();
        return;
    }
    // Bez pravidel blokujících síť se nenačte nic.
    const QPointer<WebPreviewView> self(this);
    const quint64 request = m_request;
    [[WKContentRuleListStore defaultStore]
        compileContentRuleListForIdentifier:@"PictureViewerBlockNetwork"
                     encodedContentRuleList:kBlockNetworkRules
                          completionHandler:^(WKContentRuleList *rules, NSError *) {
                              if (g_blockNetwork == nil) {
                                  g_blockNetwork = [rules retain];
                              }
                              if (self.isNull() || self->m_request != request) {
                                  return;
                              }
                              if (g_blockNetwork != nil) {
                                  self->startLoad();
                              } else {
                                  const QString failedPath = self->m_path;
                                  self->clear();
                                  emit self->failed(failedPath);
                              }
                          }];
}

void WebPreviewView::startLoad()
{
    WKWebViewConfiguration *configuration = [[[WKWebViewConfiguration alloc] init] autorelease];
    configuration.defaultWebpagePreferences.allowsContentJavaScript = NO;
    configuration.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    configuration.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeAll;
    [configuration.userContentController addContentRuleList:g_blockNetwork];

    NSView *host = reinterpret_cast<NSView *>(winId());
    PVPreviewWebView *web = [[PVPreviewWebView alloc] initWithFrame:host.bounds
                                                      configuration:configuration];
    web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    web.navigationDelegate = static_cast<PVPreviewDelegate *>(m_delegate);
    [host addSubview:web];
    m_web = web;

    NSTextField *label = [[NSTextField labelWithString:tr("Načítám…").toNSString()] retain];
    label.drawsBackground = YES;
    label.backgroundColor = NSColor.windowBackgroundColor;
    label.alignment = NSTextAlignmentCenter;
    label.frame = host.bounds;
    label.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [host addSubview:label];
    m_label = label;

    NSURL *url = [NSURL fileURLWithPath:m_path.toNSString()];
    // Přístup ke složce: uložené stránky mají obrázky a styly vedle sebe.
    m_navigation = m_utf8.isEmpty()
        ? [web loadFileURL:url allowingReadAccessToURL:url.URLByDeletingLastPathComponent]
        : [web loadData:m_utf8.toNSData()
                     MIMEType:@"text/html"
        characterEncodingName:@"UTF-8"
                      baseURL:url];
    m_utf8.clear();
}

void WebPreviewView::discard()
{
    if (m_web != nullptr) {
        PVPreviewWebView *web = static_cast<PVPreviewWebView *>(m_web);
        web.navigationDelegate = nil;
        [web stopLoading];
        [web removeFromSuperview];
        [web release];
        m_web = nullptr;
    }
    if (m_label != nullptr) {
        NSTextField *label = static_cast<NSTextField *>(m_label);
        [label removeFromSuperview];
        [label release];
        m_label = nullptr;
    }
    m_navigation = nullptr;
}

void WebPreviewView::clear()
{
    // Celé zobrazení pryč: samotné stopLoading nechá starý proces dopočítat
    // velkou stránku a další soubor by na to čekal.
    discard();
    ++m_request;
    m_loading = false;
    m_path.clear();
    m_utf8.clear();
}

void WebPreviewView::scrollPage(bool forward)
{
    // Během načítání se klávesa spolkne — "není kam rolovat" se ještě neví.
    if (m_web == nullptr || m_loading) {
        return;
    }
    NSString *script = [NSString
        stringWithFormat:@"(function(d){var e=document.scrollingElement;if(!e)return false;"
                          "if(d>0?e.scrollTop>=e.scrollHeight-innerHeight-1:e.scrollTop<=0)return false;"
                          "e.scrollTop+=d*innerHeight*0.9;return true;})(%d)",
                         forward ? 1 : -1];
    const QPointer<WebPreviewView> self(this);
    const quint64 request = m_request;
    [static_cast<PVPreviewWebView *>(m_web)
        evaluateJavaScript:script
         completionHandler:^(id moved, NSError *error) {
             if (!self.isNull() && self->m_request == request && error == nil && moved != nil
                 && ![moved boolValue]) {
                 emit self->scrollRefused(forward);
             }
         }];
}

} // namespace pictureviewer
