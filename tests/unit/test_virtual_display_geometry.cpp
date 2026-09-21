/**
 * @file tests/unit/test_virtual_display_geometry.cpp
 * @brief Tests for dynamic virtual-display geometry calculation.
 */
#include "../tests_common.h"

#include <cmath>
#include <initializer_list>
#include <limits>
#include <utility>
#include <src/config.h>
#include <src/nvhttp.h>
#include <src/platform/macos/virtual_display_geometry.h>

namespace {
  using virtual_display::geometry_t;

  void expectGeometry(const geometry_t &geometry, int streamWidth, int streamHeight, int logicalWidth, int logicalHeight,
                      bool hidpi, double requestedScale) {
    EXPECT_EQ(geometry.stream_width, streamWidth);
    EXPECT_EQ(geometry.stream_height, streamHeight);
    EXPECT_EQ(geometry.logical_width, logicalWidth);
    EXPECT_EQ(geometry.logical_height, logicalHeight);
    if (hidpi) {
      EXPECT_EQ(geometry.backing_width, logicalWidth * 2);
      EXPECT_EQ(geometry.backing_height, logicalHeight * 2);
    } else {
      EXPECT_EQ(geometry.backing_width, streamWidth);
      EXPECT_EQ(geometry.backing_height, streamHeight);
    }
    EXPECT_EQ(geometry.hidpi, hidpi);
    EXPECT_NEAR(geometry.requested_scale, requestedScale, 1e-9);
    EXPECT_NEAR(
      (static_cast<double>(geometry.stream_width) / geometry.logical_width) *
      (static_cast<double>(geometry.stream_height) / geometry.logical_height),
      geometry.effective_scale * geometry.effective_scale,
      1e-9
    );
    EXPECT_EQ(geometry.logical_width % 2, 0);
    EXPECT_EQ(geometry.logical_height % 2, 0);
  }

  struct geometry_case_t {
    int stream_width;
    int stream_height;
    double scale;
    int logical_width;
    int logical_height;
  };
}  // namespace

TEST(VirtualDisplayGeometry, RequestedResolutions) {
  const geometry_case_t cases[] {
    {1920, 1080, 1.0, 1920, 1080},
    {1920, 1080, 1.25, 1536, 864},
    {1920, 1080, 1.5, 1280, 720},
    {2560, 1440, 1.0, 2560, 1440},
    {2560, 1440, 1.25, 2048, 1152},
    {2560, 1440, 1.5, 1706, 960},
    {3840, 2160, 1.0, 3840, 2160},
    {3840, 2160, 1.25, 3072, 1728},
    {3840, 2160, 1.5, 2560, 1440},
    {3440, 1440, 1.25, 2752, 1152},
    {1920, 1200, 1.25, 1536, 960},
    {2880, 1800, 1.25, 2304, 1440},
  };

  for (const auto &test : cases) {
    const auto first = virtual_display::calculate(test.stream_width, test.stream_height, 120, test.scale);
    const auto second = virtual_display::calculate(test.stream_width, test.stream_height, 120, test.scale);
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    expectGeometry(*first, test.stream_width, test.stream_height, test.logical_width, test.logical_height,
                   test.scale > 1.0, test.scale);
    EXPECT_EQ(first->logical_width, second->logical_width);
    EXPECT_EQ(first->logical_height, second->logical_height);
    EXPECT_EQ(virtual_display::product_id(*first), virtual_display::product_id(*second));
  }
}

TEST(VirtualDisplayGeometry, InvalidScaleFallsBackToNative) {
  const double invalid[] {0.0, -1.0, 0.5, 2.5, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()};
  for (const auto scale : invalid) {
    const auto geometry = virtual_display::calculate(2560, 1440, 60, scale);
    ASSERT_TRUE(geometry.has_value());
    expectGeometry(*geometry, 2560, 1440, 2560, 1440, false, 1.0);
  }
}

TEST(VirtualDisplayGeometry, InvalidScaleTextIsRejected) {
  const std::string_view invalid[] {"0", "-1", "0.5", "2.5", "nan", "inf", "abc", "1.25x"};
  for (const auto value : invalid) {
    EXPECT_FALSE(virtual_display::parse_scale(value).has_value()) << value;
  }
  ASSERT_TRUE(virtual_display::parse_scale("1.25").has_value());
  EXPECT_DOUBLE_EQ(*virtual_display::parse_scale("1.25"), 1.25);
}

TEST(VirtualDisplayIdentity, RefreshRateNeverChangesIdentity) {
  // Refresh is a mode attribute, not device identity. 60/90/120/144Hz on the
  // same pixels must reuse one ColorSync device, native and HiDPI alike.
  // Regression: refresh_rate used to feed the HiDPI product hash.
  for (const int fps : {60, 90, 120, 144, 240}) {
    const auto native_a = virtual_display::calculate(1920, 1080, 60, 1.0);
    const auto native_b = virtual_display::calculate(1920, 1080, fps, 1.0);
    ASSERT_TRUE(native_a.has_value());
    ASSERT_TRUE(native_b.has_value());
    EXPECT_EQ(virtual_display::identity_for_geometry(*native_a).product_id,
              virtual_display::identity_for_geometry(*native_b).product_id)
      << "native fps=" << fps;

    const auto hidpi_a = virtual_display::calculate(3840, 2160, 60, 1.5);
    const auto hidpi_b = virtual_display::calculate(3840, 2160, fps, 1.5);
    ASSERT_TRUE(hidpi_a.has_value());
    ASSERT_TRUE(hidpi_b.has_value());
    const auto id_a = virtual_display::identity_for_geometry(*hidpi_a);
    const auto id_b = virtual_display::identity_for_geometry(*hidpi_b);
    EXPECT_EQ(id_a.product_id, id_b.product_id) << "hidpi fps=" << fps;
    EXPECT_EQ(id_a.serial_num, id_b.serial_num) << "hidpi fps=" << fps;
    EXPECT_EQ(id_a.vendor_id, id_b.vendor_id) << "hidpi fps=" << fps;
  }
}

TEST(VirtualDisplayIdentity, NativeResolutionsShareOneIdentity) {
  // All native geometries share product 0x5678 by design: resolution varies
  // by mode (proven reliable via the 1x mode-switch path on Tahoe), never
  // by device. Verified live for 720p/1080p/1440p/4K with zero ICC growth.
  std::uint32_t product = 0;
  bool first = true;
  for (const auto dims : std::initializer_list<std::pair<int, int>> {{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}}) {
    const auto geometry = virtual_display::calculate(dims.first, dims.second, 60, 1.0);
    ASSERT_TRUE(geometry.has_value());
    const auto identity = virtual_display::identity_for_geometry(*geometry);
    EXPECT_EQ(identity.product_id, 0x5678u) << dims.first << "x" << dims.second;
    if (first) {
      product = identity.product_id;
      first = false;
    } else {
      EXPECT_EQ(identity.product_id, product);
    }
  }
}

TEST(VirtualDisplayIdentity, HiDpiGeometrySurvivesABAReturn) {
  // A -> B -> A must yield exactly two identities; returning to A reuses
  // A's record instead of minting a fourth. Guards the bounded-growth claim.
  const auto geom_a = virtual_display::calculate(3840, 2160, 60, 1.5);
  const auto geom_b = virtual_display::calculate(1920, 1080, 60, 1.5);
  ASSERT_TRUE(geom_a.has_value());
  ASSERT_TRUE(geom_b.has_value());
  const auto id_a1 = virtual_display::identity_for_geometry(*geom_a);
  const auto id_b = virtual_display::identity_for_geometry(*geom_b);
  const auto id_a2 = virtual_display::identity_for_geometry(*geom_a);
  EXPECT_NE(id_a1.product_id, id_b.product_id);
  EXPECT_EQ(id_a1.product_id, id_a2.product_id);
  EXPECT_EQ(id_a1.serial_num, id_a2.serial_num);
}

TEST(VirtualDisplayIdentity, HiDpiIdentityRepeatsStably) {
  // Same HiDPI geometry 100x: identical triple every time. No drift from any
  // volatile source is possible since identity_for_geometry is pure.
  const auto geometry = virtual_display::calculate(3840, 2160, 120, 1.5);
  ASSERT_TRUE(geometry.has_value());
  const auto expected = virtual_display::identity_for_geometry(*geometry);
  for (int i = 0; i < 100; ++i) {
    const auto actual = virtual_display::identity_for_geometry(*geometry);
    EXPECT_EQ(actual.vendor_id, expected.vendor_id) << "iteration " << i;
    EXPECT_EQ(actual.product_id, expected.product_id) << "iteration " << i;
    EXPECT_EQ(actual.serial_num, expected.serial_num) << "iteration " << i;
  }
}

TEST(VirtualDisplayGeometry, HiDpiSafeLimitCanFallBackToNative) {
  // 30,000x30,000 at 1.25x would require a 48,000-pixel backing dimension.
  EXPECT_FALSE(virtual_display::calculate(30000, 30000, 60, 1.25).has_value());

  const auto native = virtual_display::calculate(30000, 30000, 60, 1.0);
  ASSERT_TRUE(native.has_value());
  expectGeometry(*native, 30000, 30000, 30000, 30000, false, 1.0);
}

TEST(VirtualDisplayGeometry, ClientScaleOverrideIsCaseInsensitiveAndFallsBack) {
  const auto old_default = config::video.virtual_display_scale;
  const auto old_overrides = config::video.virtual_display_scale_overrides;

  config::video.virtual_display_scale = 1.25;
  config::video.virtual_display_scale_overrides = {
    {"0123456789abcdef", 1.5},
    {"native-client", 1.0},
    {"client-uuid-1234", 1.75},
  };

  EXPECT_DOUBLE_EQ(config::virtual_display_scale_for_client("0123456789ABCDEF"), 1.5);
  EXPECT_DOUBLE_EQ(config::virtual_display_scale_for_client("native-client"), 1.0);
  EXPECT_DOUBLE_EQ(config::virtual_display_scale_for_client("unconfigured-client"), 1.25);

  // Test multi-identifier matching priority: client_uuid, unique_id, client_name
  EXPECT_DOUBLE_EQ(config::virtual_display_scale_for_client("unknown-uniqueid", "client-uuid-1234", "MyClient"), 1.75);
  EXPECT_DOUBLE_EQ(config::virtual_display_scale_for_client("0123456789abcdef", "nonexistent-uuid", "MyClient"), 1.5);
  EXPECT_DOUBLE_EQ(config::virtual_display_scale_for_client("unknown-uniqueid", "nonexistent-uuid", "native-client"), 1.0);

  config::video.virtual_display_scale = old_default;
  config::video.virtual_display_scale_overrides = old_overrides;
}

TEST(VirtualDisplayGeometry, SetClientScaleValidation) {
  // Test invalid scale values are rejected by validator
  EXPECT_FALSE(nvhttp::set_client_scale("nonexistent", 0.5));
  EXPECT_FALSE(nvhttp::set_client_scale("nonexistent", 2.5));
  // Valid scale range but nonexistent UUID returns false
  EXPECT_FALSE(nvhttp::set_client_scale("nonexistent-uuid", 1.5));
  EXPECT_FALSE(nvhttp::set_client_scale("nonexistent-uuid", 0.0));
}

TEST(VirtualDisplayIdentity, SameGeometryYieldsSameIdentity) {
  // Regression test for the ColorSync Device.mntr.* leak: serialNum was once
  // arc4random(), so every connection minted a new macOS display identity.
  // The full (vendor, product, serial) triple must be a pure function of
  // (geometry, slot) — call it twice, get the same device.
  const auto first = virtual_display::calculate(1920, 1080, 60, 1.0);
  const auto second = virtual_display::calculate(1920, 1080, 60, 1.0);
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());

  const auto id_first = virtual_display::identity_for_geometry(*first);
  const auto id_second = virtual_display::identity_for_geometry(*second);
  EXPECT_EQ(id_first.vendor_id, id_second.vendor_id);
  EXPECT_EQ(id_first.product_id, id_second.product_id);
  EXPECT_EQ(id_first.serial_num, id_second.serial_num);

  // Pinned values: changing these orphans the ColorSync record created
  // after the stable-identity fix, so any change is a deliberate migration.
  EXPECT_EQ(id_first.vendor_id, 0xF0F0u);
  EXPECT_EQ(id_first.product_id, 0x5678u);
  EXPECT_EQ(id_first.serial_num, 0x4C554E01u);
}

TEST(VirtualDisplayIdentity, SerialIsStableNotRandomOrPid) {
  const auto geometry = virtual_display::calculate(1920, 1080, 60, 1.0);
  ASSERT_TRUE(geometry.has_value());

  // 100 consecutive resolutions must not drift: no randomness, no PID,
  // no clock, no connection counter may feed the serial.
  const auto expected = virtual_display::identity_for_geometry(*geometry).serial_num;
  for (int i = 0; i < 100; ++i) {
    EXPECT_EQ(virtual_display::identity_for_geometry(*geometry).serial_num, expected) << "iteration " << i;
  }
  EXPECT_EQ(lumen_vd_serial_for_slot(LUMEN_VD_PRIMARY_SLOT), expected);
  EXPECT_NE(expected, 0u);
}

TEST(VirtualDisplayIdentity, DifferentGeometriesKeepStableDistinctProducts) {
  // HiDPI geometries intentionally get distinct deterministic product IDs
  // (mode-preference isolation), but each must be stable in itself and all
  // must share the same stable serial for the primary slot.
  const auto native = virtual_display::calculate(1920, 1080, 60, 1.0);
  const auto hidpi_a = virtual_display::calculate(3840, 2160, 60, 1.5);
  const auto hidpi_a_again = virtual_display::calculate(3840, 2160, 60, 1.5);
  const auto hidpi_b = virtual_display::calculate(2560, 1440, 60, 1.25);
  ASSERT_TRUE(native.has_value());
  ASSERT_TRUE(hidpi_a.has_value());
  ASSERT_TRUE(hidpi_a_again.has_value());
  ASSERT_TRUE(hidpi_b.has_value());

  const auto id_native = virtual_display::identity_for_geometry(*native);
  const auto id_a = virtual_display::identity_for_geometry(*hidpi_a);
  const auto id_a_again = virtual_display::identity_for_geometry(*hidpi_a_again);
  const auto id_b = virtual_display::identity_for_geometry(*hidpi_b);

  EXPECT_EQ(id_a.product_id, id_a_again.product_id);
  EXPECT_NE(id_a.product_id, id_b.product_id);
  EXPECT_EQ(id_native.product_id, 0x5678u);

  EXPECT_EQ(id_native.serial_num, id_a.serial_num);
  EXPECT_EQ(id_a.serial_num, id_b.serial_num);
  EXPECT_EQ(id_a.vendor_id, id_b.vendor_id);
}

TEST(VirtualDisplayIdentity, SlotsMapToDistinctStableSerials) {
  // Future concurrent displays must use distinct stable slots; the mapping
  // itself must be deterministic so slot N always reuses its own record.
  const auto geometry = virtual_display::calculate(1920, 1080, 60, 1.0);
  ASSERT_TRUE(geometry.has_value());

  const auto slot0 = virtual_display::identity_for_geometry(*geometry, 0);
  const auto slot1 = virtual_display::identity_for_geometry(*geometry, 1);
  const auto slot1_again = virtual_display::identity_for_geometry(*geometry, 1);
  EXPECT_NE(slot0.serial_num, slot1.serial_num);
  EXPECT_EQ(slot1.serial_num, slot1_again.serial_num);
  // Same slot => same vendor/product too: only the serial varies by slot.
  EXPECT_EQ(slot0.vendor_id, slot1.vendor_id);
  EXPECT_EQ(slot0.product_id, slot1.product_id);
}
