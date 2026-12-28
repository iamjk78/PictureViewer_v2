// Výchozí programy na macOS (Launch Services přes NSWorkspace) — Objective-C++ soubor.

#include "app/DefaultAppsDialog.hpp"

#include <QMetaObject>
#include <QCoreApplication>

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace pictureviewer {

namespace {

// Typ → cesta programu, který ho otevíral před PictureViewerem. Výchozí program
// platí pro celý systém, proto to nepatří do profilů aplikace.
NSString *const kPreviousApps = @"previousDefaultApps";

UTType *typeFor(const QString &extension)
{
    return [UTType typeWithFilenameExtension:extension.toNSString()];
}

// Podle identifikátoru, ne cesty: aplikace může být na disku vícekrát.
bool isThisApp(NSURL *app)
{
    NSString *identifier = app ? [NSBundle bundleWithURL:app].bundleIdentifier : nil;
    return identifier && [identifier isEqualToString:NSBundle.mainBundle.bundleIdentifier];
}

NSURL *previousApp(UTType *type)
{
    NSDictionary *saved = [NSUserDefaults.standardUserDefaults dictionaryForKey:kPreviousApps];
    NSString *path = saved[type.identifier];
    if ([path isKindOfClass:NSString.class] && [NSFileManager.defaultManager fileExistsAtPath:path]) {
        return [NSURL fileURLWithPath:path];
    }
    NSURL *fallback = nil;
    for (NSURL *app in [NSWorkspace.sharedWorkspace URLsForApplicationsToOpenContentType:type]) {
        if (isThisApp(app)) {
            continue;
        }
        if ([[NSBundle bundleWithURL:app].bundleIdentifier hasPrefix:@"com.apple."]) {
            return app;
        }
        fallback = fallback ?: app;
    }
    return fallback;
}

void rememberPreviousApp(UTType *type)
{
    NSURL *app = [NSWorkspace.sharedWorkspace URLForApplicationToOpenContentType:type];
    if (!app || isThisApp(app)) {
        return;
    }
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    NSMutableDictionary *saved =
        [NSMutableDictionary dictionaryWithDictionary:[defaults dictionaryForKey:kPreviousApps] ?: @{}];
    saved[type.identifier] = app.path;
    [defaults setObject:saved forKey:kPreviousApps];
}

class MacDefaultApps : public DefaultApps
{
public:
    Current current(const QString &extension) const override
    {
        @autoreleasepool {
            UTType *type = typeFor(extension);
            NSURL *app = type ? [NSWorkspace.sharedWorkspace URLForApplicationToOpenContentType:type] : nil;
            if (!app) {
                return {};
            }
            NSString *name = [NSFileManager.defaultManager displayNameAtPath:app.path];
            if ([name.pathExtension isEqualToString:@"app"]) {
                name = name.stringByDeletingPathExtension;
            }
            return {QString::fromNSString(name), isThisApp(app)};
        }
    }

    void change(const QString &extension, bool thisApp, std::function<void(bool)> done) override
    {
        @autoreleasepool {
            UTType *type = typeFor(extension);
            NSURL *app = !type ? nil : thisApp ? NSBundle.mainBundle.bundleURL : previousApp(type);
            if (!app) {
                done(false);
                return;
            }
            if (thisApp) {
                rememberPreviousApp(type);
            }
            [NSWorkspace.sharedWorkspace setDefaultApplicationAtURL:app
                                                  toOpenContentType:type
                                                  completionHandler:^(NSError *error) {
                const bool ok = error == nil;
                QMetaObject::invokeMethod(qApp, [done, ok] { done(ok); }, Qt::QueuedConnection);
            }];
        }
    }
};

} // namespace

std::unique_ptr<DefaultApps> systemDefaultApps()
{
    return std::make_unique<MacDefaultApps>();
}

} // namespace pictureviewer
