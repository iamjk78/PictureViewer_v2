#include "core/SystemThumbnail.hpp"

#import <Foundation/Foundation.h>
#import <QuickLookThumbnailing/QuickLookThumbnailing.h>

#include <memory>

namespace pictureviewer {

QImage systemThumbnail(const QString &path, int size)
{
    QImage result;
    @autoreleasepool {
        QLThumbnailGenerationRequest *request = [[[QLThumbnailGenerationRequest alloc]
              initWithFileAtURL:[NSURL fileURLWithPath:path.toNSString()]
                           size:CGSizeMake(size, size)
                          scale:1.0
            representationTypes:QLThumbnailGenerationRequestRepresentationTypeThumbnail] autorelease];

        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        // Sdílené s dokončovací funkcí: když doběhne až po vypršení limitu,
        // obrázek se uvolní s posledním držitelem.
        struct Holder {
            CGImageRef image = nullptr;
            ~Holder() { if (image != nullptr) CGImageRelease(image); }
        };
        const auto holder = std::make_shared<Holder>();
        [[QLThumbnailGenerator sharedGenerator]
            generateBestRepresentationForRequest:request
                               completionHandler:^(QLThumbnailRepresentation *thumbnail, NSError *) {
                                   if (thumbnail != nil) {
                                       holder->image = CGImageRetain(thumbnail.CGImage);
                                   }
                                   dispatch_semaphore_signal(done);
                               }];
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) != 0) {
            [[QLThumbnailGenerator sharedGenerator] cancelRequest:request];
        } else if (CGImageRef image = holder->image) {
            QImage buffer(static_cast<int>(CGImageGetWidth(image)),
                          static_cast<int>(CGImageGetHeight(image)),
                          QImage::Format_ARGB32_Premultiplied);
            buffer.fill(Qt::white);
            CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
            CGContextRef context = CGBitmapContextCreate(
                buffer.bits(), buffer.width(), buffer.height(), 8, buffer.bytesPerLine(), colors,
                static_cast<uint32_t>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Host);
            if (context != nullptr) {
                CGContextDrawImage(context, CGRectMake(0, 0, buffer.width(), buffer.height()), image);
                CGContextRelease(context);
                result = buffer;
            }
            CGColorSpaceRelease(colors);
        }
        dispatch_release(done);
    }
    return result;
}

} // namespace pictureviewer
