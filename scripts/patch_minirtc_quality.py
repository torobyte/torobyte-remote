#!/usr/bin/env python3
"""Apply Torobyte high-sharpness / low-latency desktop video tuning to deps/submodules/minirtc.

Idempotent: safe to run multiple times.
Revert completely at any time with:
  git -C deps/submodules/minirtc checkout -- .
"""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
MINIRTC = ROOT / "deps" / "submodules" / "minirtc"


def patch_file(rel_path: str, replacements: list[tuple[str, str]], label: str) -> None:
    p = MINIRTC / rel_path
    if not p.is_file():
        raise FileNotFoundError(f"[{label}] Missing file: {p}")
    src = p.read_text(encoding="utf-8")
    changed = False
    for old, new in replacements:
        if new in src:
            continue
        if old not in src:
            raise RuntimeError(f"[{label}] Pattern not found in {rel_path}:\n{old[:200]}")
        src = src.replace(old, new, 1)
        changed = True
    if changed:
        p.write_text(src, encoding="utf-8")
        print(f"[OK] Patched {rel_path} ({label})")
    else:
        print(f"[SKIP] Already patched {rel_path} ({label})")


def main() -> int:
    # 1. Faster recovery on Relay / Internet (avoid 15-60s pixelation lock-in after brief jitter)
    patch_file(
        "src/common/relay_qos_config.h",
        [
            (
                "  double alr_probe_scale = 1.5;\n"
                "  double loss_recovery_max_increase = 1.1;",
                "  double alr_probe_scale = 1.8;\n"
                "  double loss_recovery_max_increase = 1.35;",
            ),
            (
                "  int continuation_observation_ms = 500;\n"
                "  int failed_probe_backoff_ms = 15000;\n"
                "  // Probe receipts can precede the congestion caused by a short burst. Keep\n"
                "  // that evidence separate from the one-second estimate acceptance deadline.\n"
                "  int post_probe_observation_ms = 2000;\n"
                "  int post_probe_overuse_ms = 200;\n"
                "  double post_probe_drop_ratio = 0.75;\n"
                "  int failed_probe_max_backoff_ms = 60000;\n"
                "  double recovery_probe_scale = 1.2;\n"
                "  int recovery_probe_interval_ms = 5000;",
                "  int continuation_observation_ms = 350;\n"
                "  int failed_probe_backoff_ms = 3000;\n"
                "  // Probe receipts can precede the congestion caused by a short burst. Keep\n"
                "  // that evidence separate from the one-second estimate acceptance deadline.\n"
                "  int post_probe_observation_ms = 1200;\n"
                "  int post_probe_overuse_ms = 200;\n"
                "  double post_probe_drop_ratio = 0.88;\n"
                "  int failed_probe_max_backoff_ms = 12000;\n"
                "  double recovery_probe_scale = 1.35;\n"
                "  int recovery_probe_interval_ms = 2500;",
            ),
        ],
        "relay_qos_fast_recovery",
    )

    # 2. Higher network/encoder ceilings and generous keyframe overshoot allowance for crisp desktop text
    patch_file(
        "src/common/bitrate_limits.h",
        [
            (
                "inline constexpr int kDefaultMaxNetworkBitrateBps = 20'000'000;\n"
                "inline constexpr int kDefaultMaxEncoderBitrateBps = 30'000'000;\n"
                "inline constexpr int kMaxEncoderOvershootPercent = 50;\n"
                "\n"
                "struct StartingBitrates {\n"
                "  int direct_bps = 2'500'000;\n"
                "  int relay_bps = 1'500'000;",
                "inline constexpr int kDefaultMaxNetworkBitrateBps = 35'000'000;\n"
                "inline constexpr int kDefaultMaxEncoderBitrateBps = 45'000'000;\n"
                "inline constexpr int kMaxEncoderOvershootPercent = 80;\n"
                "\n"
                "struct StartingBitrates {\n"
                "  int direct_bps = 16'000'000;\n"
                "  int relay_bps = 10'000'000;",
            ),
        ],
        "bitrate_limits_crisp_desktop",
    )

    # 3. Stop EncoderBitrateAdjuster from slashing encoder bitrate in half (2.0x -> 1.25x max)
    patch_file(
        "src/transport/encoder_bitrate_adjuster.h",
        [
            (
                "    return budget > 0 ? std::clamp(produced_bits / budget, 1.0, 2.0) : 1;",
                "    return budget > 0 ? std::clamp(produced_bits / budget, 1.0, 1.25) : 1;",
            ),
        ],
        "encoder_bitrate_adjuster_gentle",
    )

    # 4. Crisp 1080p startup resolution even in Balanced mode (instead of 720p)
    patch_file(
        "src/media/resolution_adapter/resolution_adapter.cpp",
        [
            (
                "  const int max_pixels = static_cast<int>(std::min<int64_t>(\n"
                "      source_pixels, std::min(1280 * 720, GetMaxPixelsForQuality())));",
                "  const int max_pixels = static_cast<int>(std::min<int64_t>(\n"
                "      source_pixels, std::min(1920 * 1080, GetMaxPixelsForQuality())));",
            ),
        ],
        "startup_resolution_1080p",
    )

    # 5. Windows WMF: prefer PeakConstrainedVBR for ScreenContent (crisp text without CBR blocking), fallback to CBR
    patch_file(
        "src/media/video/encode/wmf/wmf_video_encoder.cpp",
        [
            (
                "    hr = SetUint(api_.Get(), CODECAPI_AVEncCommonRateControlMode,\n"
                "                 eAVEncCommonRateControlMode_CBR);\n"
                "    if (FAILED(hr)) return hr;",
                "    hr = E_FAIL;\n"
                "    if (config_.video_content_type == MiniRtcVideoContentType::ScreenContent) {\n"
                "      hr = SetUint(api_.Get(), CODECAPI_AVEncCommonRateControlMode,\n"
                "                   eAVEncCommonRateControlMode_PeakConstrainedVBR);\n"
                "    }\n"
                "    if (FAILED(hr)) {\n"
                "      hr = SetUint(api_.Get(), CODECAPI_AVEncCommonRateControlMode,\n"
                "                   eAVEncCommonRateControlMode_CBR);\n"
                "    }\n"
                "    if (FAILED(hr)) return hr;",
            ),
        ],
        "wmf_desktop_vbr",
    )

    # 6. NVIDIA NVENC: VBR + tighter QP ceiling for razor-sharp desktop text
    patch_file(
        "src/media/video/encode/nvcodec/nvidia_video_encoder.cpp",
        [
            (
                "    encodeConfig.rcParams.rateControlMode = NV_ENC_PARAMS_RC_CBR;",
                "    encodeConfig.rcParams.rateControlMode =\n"
                "        (initial_config_.video_content_type == MiniRtcVideoContentType::ScreenContent)\n"
                "            ? NV_ENC_PARAMS_RC_VBR\n"
                "            : NV_ENC_PARAMS_RC_CBR;",
            ),
            (
                "    encodeConfig.rcParams.minQP.qpIntra = 18;\n"
                "    encodeConfig.rcParams.minQP.qpInterP = 20;\n"
                "    encodeConfig.rcParams.minQP.qpInterB = 22;\n"
                "    encodeConfig.rcParams.maxQP.qpIntra = 35;\n"
                "    encodeConfig.rcParams.maxQP.qpInterP = 37;\n"
                "    encodeConfig.rcParams.maxQP.qpInterB = 40;\n"
                "\n"
                "    encodeConfig.rcParams.averageBitRate = average_bitrate_;\n"
                "    // use the default VBV buffer size\n"
                "    encodeConfig.rcParams.vbvBufferSize = 0;\n"
                "    encodeConfig.rcParams.maxBitRate = average_bitrate_;",
                "    encodeConfig.rcParams.minQP.qpIntra = 14;\n"
                "    encodeConfig.rcParams.minQP.qpInterP = 16;\n"
                "    encodeConfig.rcParams.minQP.qpInterB = 18;\n"
                "    encodeConfig.rcParams.maxQP.qpIntra = 28;\n"
                "    encodeConfig.rcParams.maxQP.qpInterP = 30;\n"
                "    encodeConfig.rcParams.maxQP.qpInterB = 34;\n"
                "\n"
                "    encodeConfig.rcParams.averageBitRate = average_bitrate_;\n"
                "    // use the default VBV buffer size\n"
                "    encodeConfig.rcParams.vbvBufferSize = 0;\n"
                "    encodeConfig.rcParams.maxBitRate =\n"
                "        (initial_config_.video_content_type == MiniRtcVideoContentType::ScreenContent)\n"
                "            ? static_cast<uint32_t>(std::min<int64_t>(static_cast<int64_t>(average_bitrate_) * 3 / 2, 45'000'000))\n"
                "            : average_bitrate_;",
            ),
        ],
        "nvenc_desktop_vbr_qp",
    )

    # 7. macOS VideoToolbox: use AverageBitRate + 1.5x peak DataRateLimits instead of rigid CBR
    patch_file(
        "src/media/video/encode/video_toolbox/video_toolbox_encoder.mm",
        [
            (
                "#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000\n"
                "  if (!low_latency) {",
                "#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000\n"
                "  if (false && !low_latency) {",
            ),
            (
                "  int data_rate_limit[2] = {std::max(1, bitrate / 8), 1};",
                "  int data_rate_limit[2] = {std::max(1, static_cast<int>((static_cast<int64_t>(bitrate) * 3) / 16)), 1};",
            ),
        ],
        "videotoolbox_vbr_peak",
    )

    # 8. OpenH264 software fallback: sharper QP ceiling for readable text
    patch_file(
        "src/media/video/encode/openh264/openh264_encoder.cpp",
        [
            (
                "  encoder_params_.iMinQp = 18;\n"
                "  encoder_params_.iMaxQp = 34;",
                "  encoder_params_.iMinQp = 14;\n"
                "  encoder_params_.iMaxQp = 28;",
            ),
        ],
        "openh264_crisp_qp",
    )

    # 9. RustDesk-style Idle Crisp Refinement: trigger a clean IDR keyframe once screen settles into static state
    patch_file(
        "src/transport/ice_transport_controller.cpp",
        [
            (
                "  if (video_network_estimate_) {\n"
                "    std::unique_lock lock(stream_senders_mutex_);",
                "  if (video_network_estimate_) {\n"
                "    std::vector<std::shared_ptr<MediaCodec>> idle_refine_codecs;\n"
                "    {\n"
                "    std::unique_lock lock(stream_senders_mutex_);",
            ),
            (
                "          if (!context->freeze_resolution && static_content_candidate &&\n"
                "              candidate_duration_ms >=\n"
                "                  VideoAdaptationPolicy::kStaticContentEnterHoldMs) {\n"
                "            context->freeze_resolution = true;",
                "          if (!context->freeze_resolution && static_content_candidate &&\n"
                "              candidate_duration_ms >=\n"
                "                  VideoAdaptationPolicy::kStaticContentEnterHoldMs) {\n"
                "            context->freeze_resolution = true;\n"
                "            if (context->codec) idle_refine_codecs.push_back(context->codec);",
            ),
        ],
        "idle_crisp_refinement_collect",
    )

    # Close the extra scope in ice_transport_controller.cpp and invoke ForceIdr() outside the mutex
    ice_path = MINIRTC / "src/transport/ice_transport_controller.cpp"
    ice_src = ice_path.read_text(encoding="utf-8")
    marker = "for (auto& refine_codec : idle_refine_codecs)"
    if marker not in ice_src:
        # Find the closing of `if (video_network_estimate_)` block
        anchor = (
            "        }\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "}\n"
            "\n"
            "void IceTransportController::OnSentPacket"
        )
        # Fallback: locate the end of UpdateVideoBitrate / OnTargetTransferRate right before next method
        idx = ice_src.find("std::vector<std::shared_ptr<MediaCodec>> idle_refine_codecs;")
        if idx == -1:
            raise RuntimeError("[idle_crisp_refinement_call] Missing collected vector")
        # Walk braces from `if (video_network_estimate_) {`
        if_pos = ice_src.rfind("if (video_network_estimate_) {", 0, idx)
        brace_open = ice_src.find("{", if_pos)
        depth = 0
        end_pos = -1
        for i in range(brace_open, len(ice_src)):
            ch = ice_src[i]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 1:
                    # This closes the inner `{ std::unique_lock ... }` if already closed; wait:
                    pass
                if depth == 0:
                    end_pos = i
                    break
        # Because we added an extra `{` right before `std::unique_lock`, the matching `}` of `if (video_network_estimate_)`
        # is actually the brace where depth reaches 1 (since we haven't added the closing `}` yet!).
        depth = 0
        target_close = -1
        for i in range(brace_open, len(ice_src)):
            ch = ice_src[i]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 1:
                    target_close = i
                    break
        if target_close == -1:
            raise RuntimeError("[idle_crisp_refinement_call] Could not locate closing brace of video_network_estimate_ block")
        insert_code = (
            "    }\n"
            "    for (auto& refine_codec : idle_refine_codecs) {\n"
            "      if (refine_codec) refine_codec->ForceIdr();\n"
            "    }\n"
            "  }"
        )
        ice_src = ice_src[:target_close] + insert_code + ice_src[target_close + 1:]
        ice_path.write_text(ice_src, encoding="utf-8")
        print("[OK] Patched src/transport/ice_transport_controller.cpp (idle_crisp_refinement_call)")
    else:
        print("[SKIP] Already patched src/transport/ice_transport_controller.cpp (idle_crisp_refinement_call)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
