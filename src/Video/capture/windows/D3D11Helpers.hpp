#pragma once

/// @file D3D11Helpers.hpp
/// Direct3D 11 helpers shared by the screen source (DXGI desktop duplication) and the window source
/// (Windows Graphics Capture): both receive GPU textures and read them back through a staging
/// texture. Private to src/Video/capture/windows.

#include "WindowsCaptureCommon.hpp"

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <cstdint>

namespace cyrtc::detail::win {

/// Creates a Direct3D 11 device on `adapter`, or on the default adapter when it is null (falling
/// back to the software rasteriser, so that capture also works in a session without a GPU).
[[nodiscard]] inline HRESULT
createD3D11Device(IDXGIAdapter *adapter, Microsoft::WRL::ComPtr<ID3D11Device> &device,
                  Microsoft::WRL::ComPtr<ID3D11DeviceContext> &context) noexcept {
    // An explicit adapter is only accepted together with D3D_DRIVER_TYPE_UNKNOWN.
    const D3D_DRIVER_TYPE explicitAdapter[] = {D3D_DRIVER_TYPE_UNKNOWN};
    const D3D_DRIVER_TYPE defaultAdapter[] = {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP};
    const D3D_DRIVER_TYPE *types = adapter != nullptr ? explicitAdapter : defaultAdapter;
    const int typeCount = adapter != nullptr ? 1 : 2;

    HRESULT result = E_FAIL;
    for (int i = 0; i < typeCount; ++i) {
        device.Reset();
        context.Reset();
        result = D3D11CreateDevice(adapter, types[i], nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, &device, nullptr, &context);
        if (SUCCEEDED(result)) {
            break;
        }
    }
    return result;
}

/// The CPU-readable copy of the last captured picture.
///
/// It is kept between frames on purpose: when nothing changes on screen, the same picture is mapped
/// and delivered again (see kIdleRepeatInterval) without touching the capture API.
class StagingTexture {
public:
    /// Makes the texture match the given description, recreating it when the size or the format
    /// changed. A recreated texture holds no picture.
    [[nodiscard]] HRESULT ensure(ID3D11Device *device, UINT width, UINT height, DXGI_FORMAT format) noexcept {
        if (texture_ != nullptr && width_ == width && height_ == height && format_ == format) {
            return S_OK;
        }
        reset();

        D3D11_TEXTURE2D_DESC description{};
        description.Width = width;
        description.Height = height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_STAGING;
        // Write access lets the screen source draw the mouse pointer into the mapped pixels.
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
        const HRESULT result = device->CreateTexture2D(&description, nullptr, &texture_);
        if (SUCCEEDED(result)) {
            width_ = width;
            height_ = height;
            format_ = format;
        }
        return result;
    }

    void reset() noexcept {
        texture_.Reset();
        width_ = 0;
        height_ = 0;
        format_ = DXGI_FORMAT_UNKNOWN;
        filled_ = false;
    }

    [[nodiscard]] ID3D11Texture2D *get() const noexcept { return texture_.Get(); }
    [[nodiscard]] UINT width() const noexcept { return width_; }
    [[nodiscard]] UINT height() const noexcept { return height_; }

    /// True once a picture was copied into the texture.
    [[nodiscard]] bool filled() const noexcept { return filled_; }
    void markFilled() noexcept { filled_ = true; }

private:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    UINT width_{0};
    UINT height_{0};
    DXGI_FORMAT format_{DXGI_FORMAT_UNKNOWN};
    bool filled_{false};
};

/// Describes a mapped B8G8R8A8 texture as a frame. The view is valid until the texture is unmapped.
[[nodiscard]] inline VideoFrameView makeBgraView(const D3D11_MAPPED_SUBRESOURCE &mapped, UINT width,
                                                 UINT height, TimePoint captureTime) noexcept {
    VideoFrameView view;
    view.format = PixelFormat::BGRA;
    view.width = static_cast<int>(width);
    view.height = static_cast<int>(height);
    view.planes[0].data = static_cast<const std::uint8_t *>(mapped.pData);
    view.planes[0].stride = static_cast<int>(mapped.RowPitch);
    view.captureTime = captureTime;
    return view;
}

} // namespace cyrtc::detail::win
