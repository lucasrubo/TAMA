// IScreenshotSystem real: só fora de teste (screenshotsystem.cpp escolhe o falso nos testes).
#include "screenshotsystem.h"

#include <QBuffer>
#include <QClipboard>
#include <QCursor>
#include <QDebug>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>

#include <atomic>

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

std::atomic<int> g_realCreated{0};

QRect toQRect(const RECT &r)
{
    return QRect(QPoint(r.left, r.top), QPoint(r.right - 1, r.bottom - 1));
}

// Copia de cada saída (monitor) que cruza `rect` o quadro atual da Desktop Duplication.
// false = alguma saída falhou (o chamador cai no GDI).
bool captureDxgi(const QRect &rect, QImage &out)
{
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        return false;
    bool covered = false;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC desc{};
            output->GetDesc(&desc);
            const QRect orect = toQRect(desc.DesktopCoordinates);
            const QRect part = orect & rect;
            if (!desc.AttachedToDesktop || part.isEmpty())
                continue;
            if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY && desc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED)
                return false;

            ComPtr<ID3D11Device> device;
            ComPtr<ID3D11DeviceContext> ctx;
            if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                         D3D11_SDK_VERSION, &device, nullptr, &ctx)))
                return false;
            ComPtr<IDXGIOutput1> output1;
            if (FAILED(output.As(&output1)))
                return false;
            ComPtr<IDXGIOutputDuplication> dup;
            if (FAILED(output1->DuplicateOutput(device.Get(), &dup)))
                return false;

            // O primeiro quadro costuma vir logo; um quadro só de cursor (LastPresentTime 0)
            // não traz a imagem, então tenta de novo.
            ComPtr<IDXGIResource> resource;
            DXGI_OUTDUPL_FRAME_INFO info{};
            bool got = false;
            for (int attempt = 0; attempt < 10 && !got; ++attempt) {
                resource.Reset();
                const HRESULT hr = dup->AcquireNextFrame(100, &info, &resource);
                if (hr == DXGI_ERROR_WAIT_TIMEOUT)
                    continue;
                if (FAILED(hr))
                    return false;
                if (info.LastPresentTime.QuadPart == 0) {
                    dup->ReleaseFrame();
                    continue;
                }
                got = true;
            }
            if (!got)
                return false;

            ComPtr<ID3D11Texture2D> frame;
            if (FAILED(resource.As(&frame))) {
                dup->ReleaseFrame();
                return false;
            }
            D3D11_TEXTURE2D_DESC td{};
            frame->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            td.MiscFlags = 0;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.SampleDesc = {1, 0};
            ComPtr<ID3D11Texture2D> staging;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &staging))) {
                dup->ReleaseFrame();
                return false;
            }
            ctx->CopyResource(staging.Get(), frame.Get());
            dup->ReleaseFrame();

            D3D11_MAPPED_SUBRESOURCE map{};
            if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)))
                return false;
            const int sx = part.x() - orect.x(), sy = part.y() - orect.y();
            const int dx = part.x() - rect.x(), dy = part.y() - rect.y();
            const int w = qMin(part.width(), int(td.Width) - sx);
            const int h = qMin(part.height(), int(td.Height) - sy);
            for (int y = 0; y < h; ++y) {
                const auto *src = static_cast<const uchar *>(map.pData) + size_t(sy + y) * map.RowPitch + sx * 4;
                memcpy(out.scanLine(dy + y) + dx * 4, src, size_t(w) * 4);
            }
            ctx->Unmap(staging.Get(), 0);
            covered = true;
        }
    }
    return covered;
}

// Plano B: GDI da tela com CAPTUREBLT (inclui janelas em camadas).
QImage captureGdi(const QRect &rect)
{
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = rect.width();
    bi.bmiHeader.biHeight = -rect.height();
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    QImage img;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, rect.width(), rect.height(), screen, rect.x(), rect.y(), SRCCOPY | CAPTUREBLT)) {
            GdiFlush();
            img = QImage(static_cast<const uchar *>(bits), rect.width(), rect.height(), rect.width() * 4,
                         QImage::Format_RGB32)
                      .copy();
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return img;
}

class WinScreenshotSystem : public IScreenshotSystem
{
public:
    QImage capture(const QRect &nativeRect) override
    {
        if (nativeRect.isEmpty())
            return {};
        QImage out(nativeRect.size(), QImage::Format_RGB32);
        out.fill(Qt::black);
        if (captureDxgi(nativeRect, out))
            return out;
        qWarning() << "[screencopy] Desktop Duplication falhou; usando GDI";
        return captureGdi(nativeRect);
    }

    bool copyImageFile(const QString &path) override
    {
        QImage img;
        QByteArray png;
        {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly))
                return false;
            png = f.readAll();
        }
        if (!img.loadFromData(png))
            return false;
        auto *mime = new QMimeData;
        mime->setImageData(img);       // CF_DIB/CF_DIBV5
        mime->setData(QStringLiteral("image/png"), png); // formato "PNG" (Paint, navegadores)
        QGuiApplication::clipboard()->setMimeData(mime);
        return true;
    }

    QPoint cursorPos() override { return QCursor::pos(); }
};

} // namespace

std::unique_ptr<IScreenshotSystem> createWinScreenshotSystem()
{
    ++g_realCreated;
    return std::make_unique<WinScreenshotSystem>();
}

int realScreenshotSystemsCreated()
{
    return g_realCreated.load();
}
