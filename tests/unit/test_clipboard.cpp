/**
 * @file tests/unit/test_clipboard.cpp
 * @brief Tests for the Foundation Sunshine clipboard wire contract.
 */
#include "src/clipboard.h"
#include "tests/tests_common.h"

#include <nlohmann/json.hpp>
#include <string>

TEST(ClipboardProtocol, RoundTripsTextFrame) {
  const std::string text = "中文 clipboard \xF0\x9F\x98\x80";
  const clipboard::payload_t payload(text.begin(), text.end());

  auto encoded = clipboard::encode_frame(clipboard::kind_e::text, 0x78563412, payload);
  ASSERT_EQ(encoded.size(), payload.size() + clipboard::wire_header_bytes);
  EXPECT_EQ(encoded[0], 1);
  EXPECT_EQ(encoded[1], static_cast<std::uint8_t>(clipboard::kind_e::text));
  EXPECT_EQ(encoded[2], 0x12);
  EXPECT_EQ(encoded[3], 0x34);
  EXPECT_EQ(encoded[4], 0x56);
  EXPECT_EQ(encoded[5], 0x78);

  const std::string_view raw(reinterpret_cast<const char *>(encoded.data()), encoded.size());
  auto decoded = clipboard::decode_frame(raw);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->kind, clipboard::kind_e::text);
  EXPECT_EQ(decoded->token, 0x78563412U);
  EXPECT_EQ(decoded->payload, payload);
}

TEST(ClipboardProtocol, RejectsMalformedFrames) {
  const clipboard::payload_t payload {'o', 'k'};
  auto encoded = clipboard::encode_frame(clipboard::kind_e::text, 0, payload);

  encoded[0] = 2;
  EXPECT_FALSE(clipboard::decode_frame(std::string_view(reinterpret_cast<const char *>(encoded.data()), encoded.size())));

  encoded[0] = 1;
  encoded[6] = 3;
  EXPECT_FALSE(clipboard::decode_frame(std::string_view(reinterpret_cast<const char *>(encoded.data()), encoded.size())));

  encoded[6] = 2;
  encoded.push_back(0);
  EXPECT_FALSE(clipboard::decode_frame(std::string_view(reinterpret_cast<const char *>(encoded.data()), encoded.size())));
}

TEST(ClipboardProtocol, RejectsOversizedInlinePayload) {
  clipboard::payload_t payload(
    clipboard::max_control_payload_bytes - clipboard::wire_header_bytes + 1,
    0x42
  );
  EXPECT_TRUE(clipboard::encode_frame(clipboard::kind_e::png, 0, payload).empty());
}

TEST(ClipboardBlobStore, StoresAndFetchesOpaquePayload) {
  clipboard::payload_t payload {0x89, 'P', 'N', 'G'};
  auto stored = clipboard::put_blob(payload, "image/png");
  ASSERT_TRUE(stored.ok) << stored.error;
  ASSERT_EQ(stored.id.size(), 36U);

  auto fetched = clipboard::get_blob(stored.id);
  ASSERT_TRUE(fetched.found);
  EXPECT_EQ(fetched.mime, "image/png");
  EXPECT_EQ(fetched.bytes, payload);
}

TEST(ClipboardBlobStore, RejectsUnsafeMime) {
  EXPECT_TRUE(clipboard::valid_mime("text/plain"));
  EXPECT_TRUE(clipboard::valid_mime("text/plain;charset=utf-8"));
  EXPECT_TRUE(clipboard::valid_mime("text/plain; charset=utf-8"));
  EXPECT_TRUE(clipboard::valid_mime("image/png"));
  EXPECT_TRUE(clipboard::valid_mime("image/jpeg"));
  EXPECT_TRUE(clipboard::valid_mime("image/webp"));
  EXPECT_TRUE(clipboard::valid_mime("image/gif"));
  EXPECT_TRUE(clipboard::valid_mime("application/octet-stream"));
  EXPECT_TRUE(clipboard::valid_mime(clipboard::file_offer_mime));
  EXPECT_FALSE(clipboard::valid_mime("text/html"));
  EXPECT_FALSE(clipboard::valid_mime("text/html; charset=utf-8"));
  EXPECT_FALSE(clipboard::valid_mime("image/svg+xml"));
  EXPECT_FALSE(clipboard::valid_mime("application/xhtml+xml"));
  EXPECT_FALSE(clipboard::valid_mime("application/javascript"));
  EXPECT_FALSE(clipboard::valid_mime("text/javascript"));
  EXPECT_FALSE(clipboard::valid_mime("text/xml"));
  EXPECT_FALSE(clipboard::valid_mime("application/xml"));
  EXPECT_FALSE(clipboard::valid_mime("text/plain;"));
  EXPECT_FALSE(clipboard::valid_mime("text/plain; charset="));
  EXPECT_FALSE(clipboard::valid_mime("text/plain; =utf-8"));
  EXPECT_FALSE(clipboard::valid_mime(" text/plain"));
  EXPECT_FALSE(clipboard::valid_mime("text/plain\r\nX-Evil: yes"));
  EXPECT_FALSE(clipboard::valid_mime("text/plain; charset=utf-8\r\nX-Evil: yes"));
  EXPECT_FALSE(clipboard::valid_mime("text//plain"));

  auto stored = clipboard::put_blob({1}, "text/plain\r\nX-Evil: yes");
  EXPECT_FALSE(stored.ok);
  EXPECT_FALSE(clipboard::put_blob({1}, "text/html").ok);
  EXPECT_FALSE(clipboard::put_blob({1}, "image/svg+xml").ok);
}

TEST(ClipboardBlobStore, EvictsOldestAndExpiresByTtl) {
  clipboard::blob_store_t::clock_t::time_point now {};
  clipboard::blob_store_t store(
    8,
    10,
    std::chrono::milliseconds(100),
    [&]() {
      return now;
    }
  );

  auto first = store.put(clipboard::payload_t(6, 1), "application/octet-stream");
  ASSERT_TRUE(first.ok);
  auto second = store.put(clipboard::payload_t(6, 2), "application/octet-stream");
  ASSERT_TRUE(second.ok);
  EXPECT_FALSE(store.get(first.id).found);
  EXPECT_TRUE(store.get(second.id).found);

  now += std::chrono::milliseconds(101);
  store.sweep_expired();
  EXPECT_FALSE(store.get(second.id).found);
}

TEST(ClipboardHttp, RejectsOversizedContentLengthBeforeBodyProcessing) {
  EXPECT_EQ(clipboard::max_blob_bytes, 64ULL * 1024 * 1024);
  const auto oversized = std::to_string(clipboard::max_blob_bytes + 1);
  EXPECT_EQ(
    clipboard::validate_blob_upload_headers(true, oversized, "image/png"),
    clipboard::blob_upload_error_e::payload_too_large
  );
  EXPECT_EQ(
    clipboard::validate_blob_upload_headers(true, "not-a-number", "image/png"),
    clipboard::blob_upload_error_e::bad_content_length
  );
  EXPECT_EQ(
    clipboard::validate_blob_upload_headers(true, "12", "text/plain;charset=utf-8"),
    clipboard::blob_upload_error_e::none
  );
  EXPECT_EQ(
    clipboard::validate_blob_upload_headers(true, "12", clipboard::file_offer_mime),
    clipboard::blob_upload_error_e::none
  );
  EXPECT_EQ(
    clipboard::validate_blob_upload_headers(true, "12", "text/plain; charset="),
    clipboard::blob_upload_error_e::bad_mime
  );
  EXPECT_EQ(
    clipboard::validate_blob_upload_headers(false, "12", "text/plain"),
    clipboard::blob_upload_error_e::disabled
  );
}

TEST(ClipboardRef, ResolvesTextWithCharsetPngAndFileOffer) {
  auto make_ref = [](const std::string &id, std::string_view mime, std::size_t size) {
    const auto s = nlohmann::json {{"id", id}, {"mime", mime}, {"size", size}}.dump();
    return clipboard::payload_t(s.begin(), s.end());
  };

  const clipboard::payload_t text {'h', 'e', 'l', 'l', 'o'};
  auto stored_text = clipboard::put_blob(text, "text/plain;charset=utf-8");
  ASSERT_TRUE(stored_text.ok);
  auto resolved_text = clipboard::resolve_ref_frame(make_ref(stored_text.id, "text/plain;charset=utf-8", text.size()));
  ASSERT_TRUE(resolved_text.has_value());
  EXPECT_EQ(resolved_text->kind, clipboard::kind_e::text);
  EXPECT_EQ(resolved_text->bytes, text);

  const clipboard::payload_t png {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  auto stored_png = clipboard::put_blob(png, "image/png");
  ASSERT_TRUE(stored_png.ok);
  auto resolved_png = clipboard::resolve_ref_frame(make_ref(stored_png.id, "image/png", png.size()));
  ASSERT_TRUE(resolved_png.has_value());
  EXPECT_EQ(resolved_png->kind, clipboard::kind_e::png);
  EXPECT_EQ(resolved_png->bytes, png);

  // Reject MIME confusion and size mismatch.
  EXPECT_FALSE(clipboard::resolve_ref_frame(make_ref(stored_png.id, clipboard::file_offer_mime, png.size())).has_value());
  EXPECT_FALSE(clipboard::resolve_ref_frame(make_ref(stored_png.id, "image/png", png.size() + 1)).has_value());

  const std::string offer_json = R"({"version":2,"id":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","type":"files","files":[{"path":"a.txt","size":5,"dir":false}]})";
  const clipboard::payload_t offer_bytes(offer_json.begin(), offer_json.end());
  auto stored_offer = clipboard::put_blob(offer_bytes, std::string(clipboard::file_offer_mime));
  ASSERT_TRUE(stored_offer.ok);
  auto resolved_offer = clipboard::resolve_ref_frame(make_ref(stored_offer.id, clipboard::file_offer_mime, offer_bytes.size()));
  ASSERT_TRUE(resolved_offer.has_value());
  EXPECT_EQ(resolved_offer->kind, clipboard::kind_e::file_offer);
  EXPECT_EQ(resolved_offer->bytes, offer_bytes);
}

TEST(ClipboardEcho, SuppressesOnlyMatchingFlavor) {
  clipboard::echo_cache_t echoes;
  const clipboard::payload_t echoed_text {'o', 'l', 'd'};
  const clipboard::payload_t new_png {0x89, 'P', 'N', 'G'};
  echoes.remember(clipboard::kind_e::text, echoed_text);

  clipboard::item_t mixed {echoed_text, new_png};
  EXPECT_TRUE(echoes.suppress(mixed));
  EXPECT_FALSE(mixed.text.has_value());
  ASSERT_TRUE(mixed.png.has_value());
  EXPECT_EQ(*mixed.png, new_png);
}

TEST(ClipboardCompound, PreservesLargeTextWithImageUsingRef) {
  clipboard::payload_t large_text(clipboard::inline_threshold_bytes + 1, 'x');
  const clipboard::payload_t png {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  constexpr std::uint32_t token = 42;

  auto frames = clipboard::encode_item_frames({large_text, png}, token);
  ASSERT_EQ(frames.size(), 2U);

  auto decode = [](const clipboard::payload_t &bytes) {
    return clipboard::decode_frame(
      std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size())
    );
  };
  auto text_ref = decode(frames[0]);
  auto image = decode(frames[1]);
  ASSERT_TRUE(text_ref.has_value());
  ASSERT_TRUE(image.has_value());
  EXPECT_EQ(text_ref->kind, clipboard::kind_e::ref);
  EXPECT_EQ(text_ref->token, token);
  EXPECT_EQ(image->kind, clipboard::kind_e::png);
  EXPECT_EQ(image->token, token);

  auto metadata = nlohmann::json::parse(text_ref->payload);
  EXPECT_EQ(metadata.at("mime"), "text/plain");
  EXPECT_EQ(metadata.at("size"), large_text.size());
  auto blob = clipboard::get_blob(metadata.at("id").get<std::string>(), true);
  ASSERT_TRUE(blob.found);
  EXPECT_EQ(blob.bytes, large_text);
}

TEST(ClipboardCompound, SingleFlavorForcesZeroToken) {
  auto decode = [](const clipboard::payload_t &bytes) {
    return clipboard::decode_frame(
      std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size())
    );
  };

  const clipboard::payload_t text {'h', 'i'};
  auto text_frames = clipboard::encode_item_frames({text, std::nullopt}, 7);
  ASSERT_EQ(text_frames.size(), 1U);
  auto decoded_text = decode(text_frames[0]);
  ASSERT_TRUE(decoded_text.has_value());
  EXPECT_EQ(decoded_text->kind, clipboard::kind_e::text);
  EXPECT_EQ(decoded_text->token, 0U);
  EXPECT_EQ(decoded_text->payload, text);

  const clipboard::payload_t png {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  auto png_frames = clipboard::encode_item_frames({std::nullopt, png}, 9);
  ASSERT_EQ(png_frames.size(), 1U);
  auto decoded_png = decode(png_frames[0]);
  ASSERT_TRUE(decoded_png.has_value());
  EXPECT_EQ(decoded_png->kind, clipboard::kind_e::png);
  EXPECT_EQ(decoded_png->token, 0U);
  EXPECT_EQ(decoded_png->payload, png);

  clipboard::payload_t large_text(clipboard::inline_threshold_bytes + 1, 'z');
  auto ref_frames = clipboard::encode_item_frames({large_text, std::nullopt}, 11);
  ASSERT_EQ(ref_frames.size(), 1U);
  auto decoded_ref = decode(ref_frames[0]);
  ASSERT_TRUE(decoded_ref.has_value());
  EXPECT_EQ(decoded_ref->kind, clipboard::kind_e::ref);
  EXPECT_EQ(decoded_ref->token, 0U);
  auto metadata = nlohmann::json::parse(decoded_ref->payload);
  auto blob = clipboard::get_blob(metadata.at("id").get<std::string>(), true);
  ASSERT_TRUE(blob.found);
  EXPECT_EQ(blob.bytes, large_text);
}

TEST(ClipboardCompound, SameTokenIsIsolatedBySession) {
  clipboard::compound_store_t store(8, 1024, std::chrono::seconds(5));
  const clipboard::payload_t text_a {'A'};
  const clipboard::payload_t text_b {'B'};
  const clipboard::payload_t png_a {1, 2};
  const clipboard::payload_t png_b {3, 4};

  auto a_text = store.add(100, 7, clipboard::kind_e::text, text_a);
  auto b_png = store.add(200, 7, clipboard::kind_e::png, png_b);
  EXPECT_TRUE(a_text.accepted);
  EXPECT_FALSE(a_text.complete);
  EXPECT_TRUE(b_png.accepted);
  EXPECT_FALSE(b_png.complete);
  EXPECT_EQ(store.entry_count(), 2U);

  auto a_complete = store.add(100, 7, clipboard::kind_e::png, png_a);
  ASSERT_TRUE(a_complete.complete);
  EXPECT_EQ(*a_complete.item.text, text_a);
  EXPECT_EQ(*a_complete.item.png, png_a);

  auto b_complete = store.add(200, 7, clipboard::kind_e::text, text_b);
  ASSERT_TRUE(b_complete.complete);
  EXPECT_EQ(*b_complete.item.text, text_b);
  EXPECT_EQ(*b_complete.item.png, png_b);
}

TEST(ClipboardCompound, PeriodicSweepExpiresWithoutFurtherMessages) {
  clipboard::compound_store_t::clock_t::time_point now {};
  clipboard::compound_store_t store(
    8,
    1024,
    std::chrono::milliseconds(100),
    [&]() {
      return now;
    }
  );
  ASSERT_TRUE(store.add(100, 7, clipboard::kind_e::text, clipboard::payload_t(128, 1)).accepted);
  EXPECT_EQ(store.entry_count(), 1U);
  EXPECT_EQ(store.byte_count(), 128U);

  now += std::chrono::milliseconds(101);
  store.sweep_expired();
  EXPECT_EQ(store.entry_count(), 0U);
  EXPECT_EQ(store.byte_count(), 0U);
}

TEST(ClipboardCompound, EnforcesEntryAndByteLimitsAndClearsSession) {
  clipboard::compound_store_t::clock_t::time_point now {};
  clipboard::compound_store_t store(2, 6, std::chrono::seconds(5), [&]() {
    return now;
  });
  EXPECT_TRUE(store.add(1, 1, clipboard::kind_e::text, clipboard::payload_t(3, 1)).accepted);
  now += std::chrono::milliseconds(1);
  EXPECT_TRUE(store.add(1, 2, clipboard::kind_e::text, clipboard::payload_t(3, 2)).accepted);
  now += std::chrono::milliseconds(1);
  EXPECT_TRUE(store.add(2, 3, clipboard::kind_e::text, clipboard::payload_t(3, 3)).accepted);
  EXPECT_LE(store.entry_count(), 2U);
  EXPECT_LE(store.byte_count(), 6U);

  store.erase_session(2);
  EXPECT_EQ(store.entry_count(), 1U);
  EXPECT_EQ(store.byte_count(), 3U);
}

TEST(ClipboardBridge, RoutesInboundAndDrainsOutbound) {
  auto &bridge = clipboard::bridge_t::instance();
  clipboard::session_id_t inbound_sid = 0;
  clipboard::payload_t inbound_payload;
  clipboard::session_id_t stopped_sid = 0;
  bridge.set_inbound_sink([&](clipboard::session_id_t sid, clipboard::payload_t bytes) {
    inbound_sid = sid;
    inbound_payload = std::move(bytes);
  });
  bridge.set_session_stop_sink([&](clipboard::session_id_t sid) {
    stopped_sid = sid;
  });

  bridge.on_inbound(7, {1, 2, 3});
  EXPECT_EQ(inbound_sid, 7U);
  EXPECT_EQ(inbound_payload, (clipboard::payload_t {1, 2, 3}));

  bridge.enqueue_outbound(7, {4, 5, 6});
  std::deque<clipboard::outbound_msg_t> messages;
  bridge.drain_outbound(messages);
  ASSERT_EQ(messages.size(), 1U);
  EXPECT_EQ(messages.front().target, 7U);
  EXPECT_EQ(messages.front().bytes, (clipboard::payload_t {4, 5, 6}));
  bridge.session_started(7);
  bridge.session_stopped(7);
  EXPECT_EQ(stopped_sid, 7U);
  bridge.set_inbound_sink({});
  bridge.set_session_stop_sink({});
}

TEST(ClipboardProtocol, RoundTripsFileOfferAndPullFrames) {
  const std::string offer_json = R"({"version":2,"id":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","type":"files","files":[{"path":"a.txt","size":5,"dir":false,"mtime":1700000000}]})";
  const clipboard::payload_t offer_payload(offer_json.begin(), offer_json.end());
  auto encoded_offer = clipboard::encode_frame(clipboard::kind_e::file_offer, 0, offer_payload);
  ASSERT_FALSE(encoded_offer.empty());
  auto decoded_offer = clipboard::decode_frame(
    std::string_view(reinterpret_cast<const char *>(encoded_offer.data()), encoded_offer.size())
  );
  ASSERT_TRUE(decoded_offer.has_value());
  EXPECT_EQ(decoded_offer->kind, clipboard::kind_e::file_offer);
  EXPECT_EQ(decoded_offer->payload, offer_payload);

  const std::string pull_json = R"({"ticket":"0123456789abcdef0123456789abcdef","id":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","index":0,"offset":0,"length":4096})";
  const clipboard::payload_t pull_payload(pull_json.begin(), pull_json.end());
  auto encoded_pull = clipboard::encode_frame(clipboard::kind_e::file_pull, 0, pull_payload);
  ASSERT_FALSE(encoded_pull.empty());
  auto decoded_pull = clipboard::decode_frame(
    std::string_view(reinterpret_cast<const char *>(encoded_pull.data()), encoded_pull.size())
  );
  ASSERT_TRUE(decoded_pull.has_value());
  EXPECT_EQ(decoded_pull->kind, clipboard::kind_e::file_pull);
  EXPECT_EQ(decoded_pull->payload, pull_payload);
}
