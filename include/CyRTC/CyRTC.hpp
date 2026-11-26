#pragma once

/// @file CyRTC.hpp
/// Umbrella header of CyRTC::Core: the session, the wire format, the jitter buffers, the clock and
/// the codec, capture and echo-cancellation interfaces.
///
/// The pipelines are separate, optional modules with their own headers:
///
///   #include <CyRTC/Audio/AudioPipeline.hpp>   // CyRTC::Audio
///   #include <CyRTC/Video/VideoPipeline.hpp>   // CyRTC::Video
///
/// CyRTC is the real-time audio/video library of the CyLink ecosystem. It runs on top of any
/// CyTransport backend and has no user interface of its own.

#include <CyRTC/Core/BitrateController.hpp>
#include <CyRTC/Core/IAudioCodec.hpp>
#include <CyRTC/Core/IEchoCanceller.hpp>
#include <CyRTC/Core/IVideoCaptureSource.hpp>
#include <CyRTC/Core/IVideoCodec.hpp>
#include <CyRTC/Core/JitterBuffer.hpp>
#include <CyRTC/Core/MediaClock.hpp>
#include <CyRTC/Core/Negotiation.hpp>
#include <CyRTC/Core/Packet.hpp>
#include <CyRTC/Core/Packetizer.hpp>
#include <CyRTC/Core/Result.hpp>
#include <CyRTC/Core/RtcSession.hpp>
#include <CyRTC/Core/Types.hpp>
#include <CyRTC/Core/VideoFrame.hpp>
#include <CyRTC/Version.hpp>
