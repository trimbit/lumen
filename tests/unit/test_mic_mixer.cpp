/**
 * @file tests/unit/test_mic_mixer.cpp
 * @brief Test src/mic_mixer.* and microphone AES-CBC payload decryption.
 */
#include <src/config.h>
#include <src/crypto.h>
#include <src/mic_mixer.h>
#include <src/network.h>
#include <src/rtsp.h>
#include <src/stream.h>
#include <src/utility.h>

#include "../tests_common.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <opus/opus.h>

namespace {
  struct opus_encoder_deleter_t {
    void operator()(OpusEncoder *encoder) const noexcept {
      if (encoder) {
        opus_encoder_destroy(encoder);
      }
    }
  };

  using opus_encoder_t = std::unique_ptr<OpusEncoder, opus_encoder_deleter_t>;

  opus_encoder_t make_encoder() {
    int error = OPUS_OK;
    opus_encoder_t encoder {
      opus_encoder_create(
        static_cast<opus_int32>(mic_mixer::sample_rate),
        1,
        OPUS_APPLICATION_AUDIO,
        &error
      )
    };
    EXPECT_EQ(error, OPUS_OK);
    EXPECT_TRUE(static_cast<bool>(encoder));
    return encoder;
  }

  std::vector<std::uint8_t> encode_frame(OpusEncoder *encoder, std::size_t sample_count, std::int16_t sample_value) {
    if (!encoder) {
      return {};
    }

    std::vector<std::int16_t> pcm(sample_count, sample_value);
    std::vector<std::uint8_t> encoded(4000);
    const auto encoded_size = opus_encode(
      encoder,
      pcm.data(),
      static_cast<int>(pcm.size()),
      encoded.data(),
      static_cast<opus_int32>(encoded.size())
    );
    EXPECT_GT(encoded_size, 0);
    if (encoded_size <= 0) {
      return {};
    }

    encoded.resize(static_cast<std::size_t>(encoded_size));
    return encoded;
  }

  std::vector<std::int16_t> decode_single_frame(const std::vector<std::uint8_t> &packet) {
    mic_mixer::mixer_t mixer;
    EXPECT_TRUE(mixer.add_source(1));
    EXPECT_TRUE(mixer.push_packet(1, packet.data(), packet.size(), 1, 20));
    for (std::size_t frame = 0; frame < mic_mixer::jitter_buffer_frames; ++frame) {
      EXPECT_FALSE(mixer.mix_next_frame().has_value());
    }
    auto decoded = mixer.mix_next_frame();
    EXPECT_TRUE(decoded.has_value());
    return decoded.value_or(std::vector<std::int16_t> {});
  }

  std::vector<std::vector<std::int16_t>> decode_frames_in_sequence(const std::vector<std::vector<std::uint8_t>> &packets) {
    mic_mixer::mixer_t mixer;
    EXPECT_TRUE(mixer.add_source(1));

    std::vector<std::vector<std::int16_t>> decoded_frames;
    decoded_frames.reserve(packets.size());
    for (std::size_t packet_index = 0; packet_index < packets.size(); ++packet_index) {
      const auto &packet = packets[packet_index];
      EXPECT_TRUE(mixer.push_packet(
        1,
        packet.data(),
        packet.size(),
        static_cast<std::uint16_t>(packet_index + 1),
        static_cast<std::uint32_t>((packet_index + 1) * 20)
      ));
    }

    for (std::size_t frame = 0; frame < mic_mixer::jitter_buffer_frames; ++frame) {
      EXPECT_FALSE(mixer.mix_next_frame().has_value());
    }
    for (std::size_t packet_index = 0; packet_index < packets.size(); ++packet_index) {
      auto decoded = mixer.mix_next_frame();
      EXPECT_TRUE(decoded.has_value());
      if (!decoded) {
        return {};
      }
      decoded_frames.emplace_back(std::move(*decoded));
    }
    return decoded_frames;
  }
}  // namespace

TEST(MicMixerTest, AcceptsOnlyTwentyMillisecondOpusFrames) {
  auto encoder = make_encoder();
  const auto twenty_ms = encode_frame(encoder.get(), mic_mixer::frame_samples, 1000);
  const auto ten_ms = encode_frame(encoder.get(), mic_mixer::frame_samples / 2, 1000);

  ASSERT_FALSE(twenty_ms.empty());
  ASSERT_FALSE(ten_ms.empty());
  EXPECT_TRUE(mic_mixer::is_valid_opus_packet(twenty_ms.data(), twenty_ms.size()));
  EXPECT_FALSE(mic_mixer::is_valid_opus_packet(ten_ms.data(), ten_ms.size()));
  EXPECT_FALSE(mic_mixer::is_valid_opus_packet(nullptr, 0));
}

TEST(MicMixerTest, MixesIndependentSourcesIntoOneFrame) {
  auto first_encoder = make_encoder();
  auto second_encoder = make_encoder();
  const auto first_packet = encode_frame(first_encoder.get(), mic_mixer::frame_samples, 6000);
  const auto second_packet = encode_frame(second_encoder.get(), mic_mixer::frame_samples, -2000);
  ASSERT_FALSE(first_packet.empty());
  ASSERT_FALSE(second_packet.empty());

  const auto first_decoded = decode_single_frame(first_packet);
  const auto second_decoded = decode_single_frame(second_packet);
  ASSERT_EQ(first_decoded.size(), mic_mixer::frame_samples);
  ASSERT_EQ(second_decoded.size(), mic_mixer::frame_samples);

  mic_mixer::mixer_t mixer;
  ASSERT_TRUE(mixer.add_source(1));
  ASSERT_TRUE(mixer.add_source(2));
  ASSERT_TRUE(mixer.push_packet(1, first_packet.data(), first_packet.size(), 1, 20));
  ASSERT_TRUE(mixer.push_packet(2, second_packet.data(), second_packet.size(), 1, 20));

  for (std::size_t frame = 0; frame < mic_mixer::jitter_buffer_frames; ++frame) {
    EXPECT_FALSE(mixer.mix_next_frame().has_value());
  }

  const auto mixed = mixer.mix_next_frame();
  ASSERT_TRUE(mixed.has_value());
  ASSERT_EQ(mixed->size(), mic_mixer::frame_samples);
  for (std::size_t sample = 0; sample < mixed->size(); ++sample) {
    const auto expected = (static_cast<std::int64_t>(first_decoded[sample]) +
                           static_cast<std::int64_t>(second_decoded[sample])) /
                          2;
    EXPECT_EQ((*mixed)[sample], expected);
  }
}

TEST(MicMixerTest, KeepsOnlyNearestFuturePackets) {
  auto encoder = make_encoder();
  std::vector<std::vector<std::uint8_t>> packets;
  for (const auto sample_value : {1000, 2000, 3000, 4000, 5000, 6000, 7000, 8000, 9000}) {
    packets.emplace_back(encode_frame(encoder.get(), mic_mixer::frame_samples, sample_value));
    ASSERT_FALSE(packets.back().empty());
  }

  mic_mixer::mixer_t mixer;
  ASSERT_TRUE(mixer.add_source(1));
  for (std::size_t packet_index = 0; packet_index < packets.size(); ++packet_index) {
    const auto &packet = packets[packet_index];
    const auto queued = mixer.push_packet(
      1,
      packet.data(),
      packet.size(),
      static_cast<std::uint16_t>(packet_index + 1),
      static_cast<std::uint32_t>((packet_index + 1) * 20)
    );
    EXPECT_EQ(queued, packet_index < 8);
  }
}

TEST(MicMixerTest, RejectsDuplicatesAndAcceptsSequenceWraparound) {
  auto encoder = make_encoder();
  const auto packet = encode_frame(encoder.get(), mic_mixer::frame_samples, 1000);
  ASSERT_FALSE(packet.empty());

  mic_mixer::mixer_t mixer;
  ASSERT_TRUE(mixer.add_source(1));
  EXPECT_TRUE(mixer.push_packet(1, packet.data(), packet.size(), 0xFFFF, 20));
  EXPECT_TRUE(mixer.push_packet(1, packet.data(), packet.size(), 0, 40));
  EXPECT_FALSE(mixer.push_packet(1, packet.data(), packet.size(), 0, 40));

  EXPECT_FALSE(mixer.mix_next_frame().has_value());
  EXPECT_FALSE(mixer.mix_next_frame().has_value());
  EXPECT_TRUE(mixer.mix_next_frame().has_value());
  EXPECT_TRUE(mixer.mix_next_frame().has_value());
}

TEST(MicMixerTest, ReordersPacketsBeforePlayout) {
  auto encoder = make_encoder();
  const auto first_packet = encode_frame(encoder.get(), mic_mixer::frame_samples, 1000);
  const auto second_packet = encode_frame(encoder.get(), mic_mixer::frame_samples, 2000);
  ASSERT_FALSE(first_packet.empty());
  ASSERT_FALSE(second_packet.empty());
  const auto expected = decode_frames_in_sequence({first_packet, second_packet});
  ASSERT_EQ(expected.size(), 2);

  mic_mixer::mixer_t mixer;
  ASSERT_TRUE(mixer.add_source(1));
  ASSERT_TRUE(mixer.push_packet(1, second_packet.data(), second_packet.size(), 2, 40));
  ASSERT_TRUE(mixer.push_packet(1, first_packet.data(), first_packet.size(), 1, 20));

  EXPECT_FALSE(mixer.mix_next_frame().has_value());
  const auto first = mixer.mix_next_frame();
  const auto second = mixer.mix_next_frame();
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(*first, expected[0]);
  EXPECT_EQ(*second, expected[1]);
}

TEST(MicMixerTest, ConcealsOneMissingFrame) {
  auto encoder = make_encoder();
  const auto first_packet = encode_frame(encoder.get(), mic_mixer::frame_samples, 1000);
  const auto third_packet = encode_frame(encoder.get(), mic_mixer::frame_samples, 3000);
  ASSERT_FALSE(first_packet.empty());
  ASSERT_FALSE(third_packet.empty());

  mic_mixer::mixer_t mixer;
  ASSERT_TRUE(mixer.add_source(1));
  ASSERT_TRUE(mixer.push_packet(1, first_packet.data(), first_packet.size(), 1, 20));
  ASSERT_TRUE(mixer.push_packet(1, third_packet.data(), third_packet.size(), 3, 60));

  EXPECT_FALSE(mixer.mix_next_frame().has_value());
  EXPECT_FALSE(mixer.mix_next_frame().has_value());
  EXPECT_TRUE(mixer.mix_next_frame().has_value());
  EXPECT_TRUE(mixer.mix_next_frame().has_value());  // Opus PLC for sequence 2
  EXPECT_TRUE(mixer.mix_next_frame().has_value());
}

TEST(MicMixerTest, AbsorbsBurstySenderWithoutDroppingSequentialPackets) {
  auto encoder = make_encoder();
  std::vector<std::vector<std::uint8_t>> packets;
  for (int i = 0; i < 8; ++i) {
    packets.emplace_back(encode_frame(encoder.get(), mic_mixer::frame_samples, static_cast<std::int16_t>((i + 1) * 500)));
    ASSERT_FALSE(packets.back().empty());
  }

  mic_mixer::mixer_t mixer;
  ASSERT_TRUE(mixer.add_source(1));

  // First burst of 4 packets (80ms) with identical arrival timestamp (like Windows Moonlight).
  for (std::uint16_t seq = 1; seq <= 4; ++seq) {
    EXPECT_TRUE(mixer.push_packet(1, packets[seq - 1].data(), packets[seq - 1].size(), seq, 100));
  }

  // Initial 2-frame jitter buffer prefill.
  EXPECT_FALSE(mixer.mix_next_frame().has_value());
  EXPECT_FALSE(mixer.mix_next_frame().has_value());

  // Drain all 4 frames from burst 1 + 1 PLC frame (simulating a 100ms gap before burst 2 arrives).
  for (int i = 0; i < 5; ++i) {
    EXPECT_TRUE(mixer.mix_next_frame().has_value());
  }

  // Second burst of 4 sequential packets arrives after 1 PLC slot has already elapsed.
  // None of seq 5..8 should be dropped as late, nor should timeline_reanchors trigger.
  for (std::uint16_t seq = 5; seq <= 8; ++seq) {
    EXPECT_TRUE(mixer.push_packet(1, packets[seq - 1].data(), packets[seq - 1].size(), seq, 190));
  }

  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(mixer.mix_next_frame().has_value());
  }

  const auto stats = mixer.take_stats();
  EXPECT_EQ(stats.late_packets, 0u);
  EXPECT_EQ(stats.timeline_reanchors, 0u);
  EXPECT_EQ(stats.plc_frames, 1u);
}

TEST(MicMixerTest, DecryptsClientAesCbcMicrophonePayloadAndMapsMicPort) {
  EXPECT_EQ(stream::MIC_STREAM_PORT, 12);
  EXPECT_EQ(net::map_port(stream::MIC_STREAM_PORT), config::sunshine.port + 12);

  auto encoder = make_encoder();
  const auto opus_packet = encode_frame(encoder.get(), mic_mixer::frame_samples, 4000);
  ASSERT_FALSE(opus_packet.empty());

  const crypto::aes_t key {
    0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87,
    0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F
  };
  const std::uint32_t av_ri_key_id = 0x11223344u;
  const std::uint16_t seq = 42u;

  crypto::aes_t iv(16, 0);
  const auto iv_seq_be = util::endian::big<std::uint32_t>(av_ri_key_id + seq);
  std::memcpy(iv.data(), &iv_seq_be, sizeof(iv_seq_be));

  crypto::cipher::cbc_t encryptor(key, true);
  std::vector<std::uint8_t> ciphertext(crypto::cipher::round_to_pkcs7_padded(opus_packet.size()) + 16);
  const int enc_bytes = encryptor.encrypt(
    std::string_view(reinterpret_cast<const char *>(opus_packet.data()), opus_packet.size()),
    ciphertext.data(),
    &iv
  );
  ASSERT_GT(enc_bytes, 0);
  ciphertext.resize(static_cast<std::size_t>(enc_bytes));

  crypto::cipher::cbc_t decryptor(key, true);
  std::vector<std::uint8_t> decrypted;
  ASSERT_EQ(
    decryptor.decrypt(
      std::string_view(reinterpret_cast<const char *>(ciphertext.data()), ciphertext.size()),
      decrypted,
      &iv
    ),
    0
  );
  EXPECT_EQ(decrypted, opus_packet);
  EXPECT_TRUE(mic_mixer::is_valid_opus_packet(decrypted.data(), decrypted.size()));
}
