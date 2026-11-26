#pragma once

#include <CyRTC/Core/IEchoCanceller.hpp>
#include <memory>
#include <string_view>

namespace cyrtc {
/// SpeexDSP when linked; otherwise a portable normalized LMS echo-path estimator.
/// Allocate with prepare() before processing. All subsequent calls require one owner thread.
class EchoCanceller final : public IEchoCanceller {
public:
    EchoCanceller();
    ~EchoCanceller() override;
    Status prepare(const EchoCancellerConfig &config) override;
    void process(std::span<const float> render, std::span<const float> capture,
                 std::span<float> output) noexcept override;
    void reset() noexcept override;
    [[nodiscard]] EchoCancellerStats stats() const noexcept override;
    [[nodiscard]] std::string_view backend() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace cyrtc
