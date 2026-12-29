/// @file
/// @brief The Cauchy Reed-Solomon erasure decoder over GF(2^8) that recovers
/// lost units of a frame from its parity units.
///
/// A frame of k source units is sent with m parity units. Parity row r is the
/// sum over sources s of a coefficient times source s, in GF(2^8) with the
/// polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11d). The coefficient is
/// `1 / (r XOR ((m + s) mod 256))`, or 255 where that XOR is 0.
///
/// Up to 256 units in all this is Jerasure's original Cauchy coding matrix for
/// w = 8, and any k received units recover the frame. Past 256 the column
/// values repeat every 256 sources, so sources s and s + 256 have the same
/// coefficient in every row; a frame that loses both cannot be recovered.
#pragma once

#include "libchiaking/detail/expected.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace libchiaking::net::protocol::remote_play {

/// @brief Why the sources could not be recovered.
enum class CauchyFec8Error : std::uint8_t {
  /// @brief k or m is 0, or k + m exceeds the most units a frame may have.
  invalid_counts,
  /// @brief The slots do not number k + m, or the units differ in size or are
  /// empty.
  invalid_size,
  /// @brief Fewer than k units, or fewer parity units than missing sources.
  insufficient_units,
  /// @brief The lost sources cannot be told apart from the parity received.
  singular,
  /// @brief A received parity unit left over after recovery disagrees with
  /// the recovered frame.
  inconsistent,
};

/// @brief The Cauchy decoder that solves a frame's lost source units from its
/// parity units.
///
/// It picks as many received parity rows as there are lost sources whose
/// coefficients over the lost sources can be inverted, removes the received
/// sources from each picked row, then multiplies by the inverse. Region
/// products come from gf-complete's default GF(2^8) method, NEON nibble
/// lookups on AArch64 builds. Not thread-safe; each assembler owns one.
class CauchyFec8Decoder {
 public:
  /// @brief The coefficient of source `source` in parity row `row` of a frame
  /// with `parity` parity units.
  ///
  /// @param row The parity row.
  /// @param source The source index.
  /// @param parity The number of parity units.
  /// @return The coefficient.
  [[nodiscard]] static auto coefficient(std::size_t row, std::size_t source,
                                        std::size_t parity) noexcept
      -> std::uint8_t;

  /// @brief Whether the lost sources can be solved from the parity received,
  /// checked without touching any unit.
  ///
  /// The solve is kept, so `recover` for the same units does not repeat it.
  ///
  /// @param lost The lost source indexes, in order.
  /// @param rows The received parity rows, in order.
  /// @param m The number of parity units.
  /// @return Whether recovery would find as many usable rows as lost sources.
  [[nodiscard]] auto solvable(const std::vector<std::size_t>& lost,
                              const std::vector<std::size_t>& rows,
                              std::size_t m) -> bool;

  /// @brief Recovers the k source units of a frame.
  ///
  /// For frames over 256 units that received more parity than recovery used,
  /// one unused parity unit is rebuilt from the recovered frame and compared,
  /// so a wrong recovery is reported instead of returned.
  ///
  /// Received sources are moved into the result; lost sources are given fresh
  /// buffers.
  ///
  /// @param slots The k source slots then the m parity slots; empty optionals
  ///     are lost units. All units must be the same size.
  /// @param k The number of source units.
  /// @param m The number of parity units.
  /// @return The k sources, in order.
  /// @retval CauchyFec8Error::invalid_counts The counts are out of range.
  /// @retval CauchyFec8Error::invalid_size The slots are malformed.
  /// @retval CauchyFec8Error::insufficient_units Too few units arrived.
  /// @retval CauchyFec8Error::singular The lost sources cannot be solved.
  /// @retval CauchyFec8Error::inconsistent The recovered frame disagrees with
  ///     a parity unit.
  [[nodiscard]] auto recover(
      std::vector<std::optional<std::vector<std::byte>>> slots, std::size_t k,
      std::size_t m)
      -> Expected<std::vector<std::vector<std::byte>>, CauchyFec8Error>;

 private:
  /// @brief The number of field elements; frames past it repeat columns.
  static constexpr std::size_t field_size = 256;
  /// @brief The Jerasure word size: one byte per symbol.
  static constexpr int word_size = 8;

  /// @brief Initialises Jerasure's default GF(2^8) field once per process.
  ///
  /// @return Whether the field is ready.
  static auto field_ready() noexcept -> bool;

  /// @brief Picks parity rows whose coefficients over the lost sources can be
  /// inverted, and inverts them.
  ///
  /// @param lost The lost source indexes.
  /// @param rows The received parity rows.
  /// @param m The number of parity units.
  /// @return Whether as many rows as lost sources were found; picked_ and
  ///     inverse_ then hold them.
  auto invert(const std::vector<std::size_t>& lost,
              const std::vector<std::size_t>& rows, std::size_t m) -> bool;

  /// @brief The lost sources, parity rows and parity count picked_ and
  /// inverse_ were solved for.
  struct Solved {
    /// @brief The lost source indexes.
    std::vector<std::size_t> lost;
    /// @brief The received parity rows.
    std::vector<std::size_t> rows;
    /// @brief The number of parity units.
    std::size_t m{};
  };

  /// @brief What the last solve was for, so recovery reuses it.
  std::optional<Solved> solved_;
  /// @brief The parity rows picked, one per lost source.
  std::vector<std::size_t> picked_;
  /// @brief The inverse of the picked rows' coefficients over the lost
  /// sources, row-major: lost source by picked row.
  std::vector<std::uint8_t> inverse_;
};

}  // namespace libchiaking::net::protocol::remote_play
