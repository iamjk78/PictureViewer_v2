// HEIC/HEIF na Windows přes dekodér systému (WIC). Qt ho tam nemá; na macOS ho
// dodává plugin qmacheif. Vlastní dekodér HEVC se nepřibaluje kvůli patentům, takže
// v systému musí být rozšíření HEIF Image Extension a HEVC Video Extensions.
//
// Plugin je vložený do programu a registruje se v SafeImage.cpp, takže HEIC čte
// QImageReader všude stejně jako ostatní formáty.
#define QT_STATICPLUGIN

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <QByteArray>
#include <QColorSpace>
#include <QIODevice>
#include <QImage>
#include <QImageIOHandler>
#include <QImageIOPlugin>
#include <QList>
#include <QVariant>

#include <limits>

using Microsoft::WRL::ComPtr;

namespace {

constexpr qint64 kMaxFileBytes = 512LL * 1024 * 1024;

// Jen podle obsahu: přejmenovaný JPEG s příponou .heic má číst dekodér JPEG.
bool hasHeifSignature(QIODevice *device)
{
    const QByteArray head = device->peek(12);
    if (head.size() < 12 || head.sliced(4, 4) != "ftyp") {
        return false;
    }
    static const QList<QByteArray> brands = {"heic", "heix", "heim", "heis", "hevc", "hevx",
                                             "mif1", "msf1"};
    return brands.contains(head.sliced(8, 4));
}

// Obrázky se čtou i ve vláknech na pozadí, kde COM ještě neběží. Ve vlákně okna už
// běží v jiném režimu (RPC_E_CHANGED_MODE) a neodhlašuje se.
class ComScope
{
public:
    ComScope() : m_result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope()
    {
        if (SUCCEEDED(m_result)) {
            CoUninitialize();
        }
    }
    Q_DISABLE_COPY_MOVE(ComScope)

private:
    HRESULT m_result;
};

class HeifHandler : public QImageIOHandler
{
public:
    bool canRead() const override
    {
        if (m_done) {
            return false;
        }
        if (!m_opened && !hasHeifSignature(device())) {
            return false;
        }
        setFormat("heic");
        return true;
    }

    bool read(QImage *image) override
    {
        if (m_done || !open()) {
            return false;
        }
        m_done = true;

        ComPtr<IWICFormatConverter> converter;
        if (FAILED(m_factory->CreateFormatConverter(&converter))
            || FAILED(converter->Initialize(m_frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                            WICBitmapDitherTypeNone, nullptr, 0.0,
                                            WICBitmapPaletteTypeCustom))) {
            return false;
        }
        QImage result;
        // Hlídá i limit paměti QImageReaderu (rozměry v hlavičce si soubor vymyslí).
        if (!allocateImage(m_size, QImage::Format_ARGB32_Premultiplied, &result)
            || result.sizeInBytes() > std::numeric_limits<int>::max()
            || FAILED(converter->CopyPixels(nullptr, static_cast<UINT>(result.bytesPerLine()),
                                            static_cast<UINT>(result.sizeInBytes()), result.bits()))) {
            return false;
        }
        if (const QColorSpace colorSpace = embeddedColorSpace(); colorSpace.isValid()) {
            result.setColorSpace(colorSpace);   // fotky z iPhonu jsou v Display P3
        }
        *image = result;
        return true;
    }

    bool supportsOption(ImageOption option) const override
    {
        return option == Size || option == ImageFormat;
    }

    // Otočení se nehlásí: dekodér Windows ho podle dostupných zkušeností použije sám,
    // druhé použití by fotku otočilo dvakrát. Hlídá to test heif_isDecoded.
    QVariant option(ImageOption option) const override
    {
        if (option == ImageFormat) {
            return QImage::Format_ARGB32_Premultiplied;
        }
        if (option == Size && const_cast<HeifHandler *>(this)->open()) {
            return m_size;
        }
        return {};
    }

private:
    bool open()
    {
        if (m_opened) {
            return m_frame != nullptr;
        }
        if (!canRead()) {
            return false;
        }
        m_opened = true;
        if (!device()->isSequential() && device()->size() > kMaxFileBytes) {
            return false;
        }
        m_data = device()->read(kMaxFileBytes);

        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0;
        UINT height = 0;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&m_factory)))
            || FAILED(m_factory->CreateStream(&stream))
            || FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE *>(m_data.data()),
                                                   static_cast<DWORD>(m_data.size())))
            || FAILED(m_factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                         WICDecodeMetadataCacheOnDemand, &decoder))
            || FAILED(decoder->GetFrame(0, &frame))
            || FAILED(frame->GetSize(&width, &height))) {
            return false;
        }
        constexpr UINT kMaxSide = std::numeric_limits<int>::max();
        if (width == 0 || height == 0 || width > kMaxSide || height > kMaxSide) {
            return false;
        }
        m_size = QSize(static_cast<int>(width), static_cast<int>(height));
        m_frame = frame;
        return true;
    }

    QColorSpace embeddedColorSpace() const
    {
        UINT count = 0;
        ComPtr<IWICColorContext> context;
        if (FAILED(m_frame->GetColorContexts(0, nullptr, &count)) || count == 0
            || FAILED(m_factory->CreateColorContext(&context))
            || FAILED(m_frame->GetColorContexts(1, context.GetAddressOf(), &count))) {
            return {};
        }
        WICColorContextType type = WICColorContextUninitialized;
        UINT size = 0;
        if (FAILED(context->GetType(&type)) || type != WICColorContextProfile
            || FAILED(context->GetProfileBytes(0, nullptr, &size)) || size == 0) {
            return {};
        }
        QByteArray profile(static_cast<qsizetype>(size), Qt::Uninitialized);
        if (FAILED(context->GetProfileBytes(size, reinterpret_cast<BYTE *>(profile.data()), &size))) {
            return {};
        }
        return QColorSpace::fromIccProfile(profile);
    }

    // Pořadí je důležité: objekty COM zanikají před ComScope a data až po nich.
    ComScope m_com;
    QByteArray m_data;
    ComPtr<IWICImagingFactory> m_factory;
    ComPtr<IWICBitmapFrameDecode> m_frame;
    QSize m_size;
    bool m_opened = false;
    bool m_done = false;
};

} // namespace

// Mimo jmenný prostor kvůli Q_IMPORT_PLUGIN.
class HeifImagePlugin : public QImageIOPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QImageIOHandlerFactoryInterface_iid FILE "HeifImagePlugin.json")

public:
    Capabilities capabilities(QIODevice *device, const QByteArray &format) const override
    {
        if (!format.isEmpty() && format != "heic" && format != "heif") {
            return {};
        }
        if (device == nullptr) {
            return format.isEmpty() ? Capabilities() : Capabilities(CanRead);
        }
        return device->isReadable() && hasHeifSignature(device) ? Capabilities(CanRead)
                                                                : Capabilities();
    }

    QImageIOHandler *create(QIODevice *device, const QByteArray &format) const override
    {
        auto *handler = new HeifHandler;
        handler->setDevice(device);
        handler->setFormat(format);
        return handler;
    }
};

#include "HeifImagePlugin_win.moc"
