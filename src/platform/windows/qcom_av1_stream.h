/**
 * @file src/platform/windows/qcom_av1_stream.h
 * @brief AV1 Main 10 validation and color signaling for the Windows ARM64 encoder.
 */
#pragma once
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/cbs.h>
// The private C header has a CodedBitstreamAV1Context field named 'class'.
#pragma push_macro("class")
#define class av1_class_field
#include <libavcodec/cbs_av1.h>
#pragma pop_macro("class")
}
#include <cstring>
#include <vector>

namespace video::qcom {
  // The hardware supplies a sequence header at startup and repeats one on
  // each random access picture. Only those headers need color metadata.
  inline bool av1_sequence(const AVCodecContext &settings, AVPacket &packet, bool picture) {
    struct Parsed {
      CodedBitstreamContext *ctx = nullptr;
      CodedBitstreamFragment frag {};

      ~Parsed() {
        ff_cbs_fragment_free(&frag);
        ff_cbs_close(&ctx);
      }
    } parsed;

    if (ff_cbs_init(&parsed.ctx, AV_CODEC_ID_AV1, nullptr) < 0) {
      return false;
    }
    auto &frag = parsed.frag;
    static constexpr CodedBitstreamUnitType sequence_only[] = {AV1_OBU_SEQUENCE_HEADER};
    parsed.ctx->decompose_unit_types = sequence_only;
    parsed.ctx->nb_decompose_unit_types = 1;
    if (ff_cbs_read_packet(parsed.ctx, &frag, &packet) < 0) {
      return false;
    }
    bool seen_sequence = false, seen_picture = false;
    for (int i = 0; i < frag.nb_units; ++i) {
      auto &unit = frag.units[i];
      if (unit.type == AV1_OBU_FRAME || unit.type == AV1_OBU_FRAME_HEADER) {
        if (!seen_sequence) {
          return false;
        }
        seen_picture = true;
      }
      if (unit.type != AV1_OBU_SEQUENCE_HEADER) {
        continue;
      }
      if (seen_sequence || !unit.content || ff_cbs_make_unit_writable(parsed.ctx, &unit) < 0) {
        return false;
      }
      auto &seq = static_cast<AV1RawOBU *>(unit.content)->obu.sequence_header;
      auto &color = seq.color_config;
      if (seq.seq_profile != AV_PROFILE_AV1_MAIN || !color.high_bitdepth || color.twelve_bit || color.mono_chrome || !color.subsampling_x || !color.subsampling_y || seq.max_frame_width_minus_1 + 1 != settings.width || seq.max_frame_height_minus_1 + 1 != settings.height) {
        return false;
      }
      seen_sequence = true;
      if (!picture) {
        continue;
      }
      color.color_description_present_flag = 1;
      color.color_primaries = static_cast<uint8_t>(settings.color_primaries);
      color.transfer_characteristics = static_cast<uint8_t>(settings.color_trc);
      color.matrix_coefficients = static_cast<uint8_t>(settings.colorspace);
      color.color_range = settings.color_range == AVCOL_RANGE_JPEG;
    }
    if (!seen_sequence || picture != seen_picture) {
      return false;
    }
    return !picture || ff_cbs_write_packet(parsed.ctx, &packet, &frag) >= 0;
  }

  inline bool av1_header_matches(const AVCodecContext &settings, const std::vector<uint8_t> &header) {
    if (header.empty() || header.size() > 256) {
      return false;
    }
    AVPacket *packet = av_packet_alloc();
    if (!packet) {
      return false;
    }
    bool ok = av_new_packet(packet, static_cast<int>(header.size())) == 0;
    if (ok) {
      std::memcpy(packet->data, header.data(), header.size());
      ok = av1_sequence(settings, *packet, false);
    }
    av_packet_free(&packet);
    return ok;
  }
}  // namespace video::qcom
