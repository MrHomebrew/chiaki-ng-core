#include "tests/unit/core/net/protocol/remote_play/stream/video_assembler_rig.hpp"

#include "src/core/net/protocol/remote_play/stream/cauchy_fec8.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace remote_play_test {
namespace {

namespace remote_play = libchiaking::net::protocol::remote_play;

class VideoAssemblerRecovery : public VideoAssemblerRig {};

TEST_F(VideoAssemblerRecovery, RecoversWithTheFecCountOfTheFirstUnit) {
  EXPECT_TRUE(assembler.push(unit(1, 0, 3, 1, bytes({0, 0, 1, 2}))));
  auto changed = unit(1, 2, 3, 0, bytes({0, 0, 0x8e, 0}));
  changed.adaptive_stream_index = 2;
  const auto frame = assembler.push(changed);
  ASSERT_TRUE(completes(frame));
  EXPECT_EQ(frame.value()->bytes, bytes({1, 2, 3, 4}));
  EXPECT_EQ(frame.value()->adaptive_stream_index, 2U);
}

TEST_F(VideoAssemblerRecovery, RecoversASourceUnitFromParity) {
  EXPECT_TRUE(pending(assembler.push(unit(9, 0, 3, 1, bytes({0, 0, 1, 2})))));
  const auto parity = assembler.push(unit(9, 2, 3, 1, bytes({0, 0, 0x8e, 0})));
  ASSERT_TRUE(completes(parity));
  EXPECT_EQ(parity.value()->frame_index, 9U);
  EXPECT_EQ(parity.value()->codec, 0x65U);
  EXPECT_EQ(parity.value()->bytes, bytes({1, 2, 3, 4}));
  remote_play::VideoAssembler no_loss;
  EXPECT_TRUE(no_loss.push(unit(9, 0, 3, 1, bytes({0, 0, 1, 2}))));
  const auto complete = no_loss.push(unit(9, 1, 3, 1, bytes({0, 0, 3, 4})));
  ASSERT_TRUE(completes(complete));
  EXPECT_EQ(parity.value()->bytes, complete.value()->bytes);
  EXPECT_FALSE(assembler.push(unit(9, 1, 3, 1, bytes({0, 0, 3, 4}))));
  const auto following = assembler.push(unit(10, 0, 1, 0, bytes({0, 0, 5})));
  ASSERT_TRUE(completes(following));
  EXPECT_EQ(following.value()->bytes, bytes({5}));
}

/// A frame of 280 four-byte sources and 20 parity units.
struct LargeFrame {
  static constexpr std::uint16_t total = 300;
  static constexpr std::uint16_t fec = 20;
  static constexpr std::uint16_t sources = total - fec;

  static auto multiply(std::uint8_t a, std::uint8_t b) -> std::uint8_t {
    std::uint8_t product = 0;
    while (b != 0) {
      if ((b & 1U) != 0) product ^= a;
      const bool overflow = (a & 0x80U) != 0;
      a = static_cast<std::uint8_t>(a << 1U);
      if (overflow) a ^= 0x1dU;
      b = static_cast<std::uint8_t>(b >> 1U);
    }
    return product;
  }

  LargeFrame() {
    for (std::uint16_t source = 0; source < sources; ++source) {
      const auto low = static_cast<std::byte>(source & 0xffU);
      const auto high = static_cast<std::byte>(source >> 8U);
      units.push_back({std::byte{0}, std::byte{0}, low, high});
      expected.push_back(low);
      expected.push_back(high);
    }
    for (std::uint16_t row = 0; row < fec; ++row) {
      std::vector<std::byte> parity(4);
      for (std::uint16_t source = 0; source < sources; ++source) {
        const auto factor =
            remote_play::CauchyFec8Decoder::coefficient(row, source, fec);
        for (std::size_t offset = 0; offset < parity.size(); ++offset)
          parity[offset] ^= static_cast<std::byte>(multiply(
              factor, std::to_integer<std::uint8_t>(units[source][offset])));
      }
      units.push_back(parity);
    }
  }

  std::vector<std::vector<std::byte>> units;
  std::vector<std::byte> expected;
};

TEST_F(VideoAssemblerRecovery, RecoversAFrameOverTwoHundredFiftySixUnits) {
  const LargeFrame frame;
  // Sources 0, 1 and 270 are lost; the frame completes once enough parity
  // arrives
  std::optional<remote_play::AssembledVideoFrame> assembled;
  for (std::uint16_t index = 2; index < LargeFrame::total; ++index) {
    if (index == 270) continue;
    auto pushed = assembler.push(unit(21, index, LargeFrame::total,
                                      LargeFrame::fec, frame.units[index]));
    ASSERT_TRUE(pushed) << "unit " << index;
    if (*pushed) {
      assembled = std::move(**pushed);
      break;
    }
  }
  ASSERT_TRUE(assembled);
  EXPECT_EQ(assembled->bytes, frame.expected);
}

TEST_F(VideoAssemblerRecovery, WaitsForAUnitWhenLostSourcesAreAlike) {
  EXPECT_TRUE(completes(assembler.push(unit(1, 0, 1, 0, bytes({0, 0, 1})))));
  assembler.mark_complete(1);
  const LargeFrame frame;
  // Sources 10 and 266 have the same coefficient in every row, so no parity
  // tells them apart; source 266, late, completes the frame
  for (std::uint16_t index = 0; index + 1 < LargeFrame::total; ++index) {
    if (index == 10 || index == 266) continue;
    EXPECT_TRUE(pending(assembler.push(unit(
        2, index, LargeFrame::total, LargeFrame::fec, frame.units[index]))))
        << "unit " << index;
  }
  EXPECT_FALSE(assembler.take_loss());
  const auto late = assembler.push(
      unit(2, 266, LargeFrame::total, LargeFrame::fec, frame.units[266]));
  ASSERT_TRUE(completes(late));
  EXPECT_EQ(late.value()->bytes, frame.expected);
  EXPECT_FALSE(assembler.take_loss());
}

TEST_F(VideoAssemblerRecovery, GivesUpAlikeLostSourcesAtTheLastUnit) {
  EXPECT_TRUE(completes(assembler.push(unit(1, 0, 1, 0, bytes({0, 0, 1})))));
  assembler.mark_complete(1);
  const LargeFrame frame;
  for (std::uint16_t index = 0; index < LargeFrame::total; ++index) {
    if (index == 10 || index == 266) continue;
    EXPECT_TRUE(pending(assembler.push(unit(
        2, index, LargeFrame::total, LargeFrame::fec, frame.units[index]))))
        << "unit " << index;
  }
  EXPECT_TRUE(loss_is(assembler.take_loss(), 2, 2, true));
  EXPECT_EQ(assembler.large_failures(), 1U);
  EXPECT_EQ(error_of(assembler.push(unit(2, 266, LargeFrame::total,
                                         LargeFrame::fec, frame.units[266]))),
            remote_play::VideoAssemblerError::stale_frame);
}

TEST_F(VideoAssemblerRecovery, RecoversAFrameFromParityAlone) {
  EXPECT_TRUE(
      pending(assembler.push(unit(11, 2, 4, 2, bytes({0, 0, 0x8f, 0xf6})))));
  const auto second =
      assembler.push(unit(11, 3, 4, 2, bytes({0, 0, 0x7b, 0xf7})));
  ASSERT_TRUE(completes(second));
  EXPECT_EQ(second.value()->bytes, bytes({1, 2, 3, 4}));
}

TEST_F(VideoAssemblerRecovery, StripsThePaddingOfARecoveredUnit) {
  EXPECT_TRUE(assembler.push(unit(12, 0, 3, 1, bytes({0, 1, 1}))));
  const auto recovered =
      assembler.push(unit(12, 2, 3, 1, bytes({0, 1, 0x8e, 2})));
  ASSERT_TRUE(completes(recovered));
  EXPECT_EQ(recovered.value()->bytes, bytes({1, 3, 4}));
}

TEST_F(VideoAssemblerRecovery, GivesUpAFrameWhosePaddingExceedsItsUnit) {
  EXPECT_TRUE(assembler.push(unit(20, 0, 3, 1, bytes({0, 3, 1}))));
  EXPECT_EQ(error_of(assembler.push(unit(20, 2, 3, 1, bytes({0, 0, 0x8e, 0})))),
            remote_play::VideoAssemblerError::invalid_unit);
  EXPECT_EQ(error_of(assembler.push(unit(20, 1, 3, 1, bytes({0, 0, 3, 4})))),
            remote_play::VideoAssemblerError::stale_frame);
  const auto next = assembler.push(unit(21, 0, 1, 0, bytes({0, 0, 9})));
  ASSERT_TRUE(completes(next));
  EXPECT_EQ(next.value()->bytes, bytes({9}));
}

TEST_F(VideoAssemblerRecovery, RefusesParityUnitsOfDifferentLengths) {
  EXPECT_TRUE(assembler.push(unit(22, 2, 4, 2, bytes({0, 0, 0x8f, 0xf6}))));
  EXPECT_EQ(error_of(assembler.push(unit(22, 3, 4, 2, bytes({0x7b})))),
            remote_play::VideoAssemblerError::invalid_unit);
}

TEST_F(VideoAssemblerRecovery, RefusesARecoveredUnitWithInvalidPadding) {
  EXPECT_TRUE(assembler.push(unit(23, 0, 3, 1, bytes({0, 0, 1, 2}))));
  EXPECT_EQ(error_of(assembler.push(unit(23, 2, 3, 1, bytes({0, 2, 0x8e, 0})))),
            remote_play::VideoAssemblerError::invalid_unit);
}

}  // namespace
}  // namespace remote_play_test
