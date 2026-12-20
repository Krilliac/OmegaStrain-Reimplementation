#pragma once

#include "omega/persistence/save_database.h"
#include "omega/runtime/free_fly_camera.h"

#include <expected>
#include <optional>
#include <string_view>

namespace omega::app {
enum class InspectionBookmarkError { InvalidLevel, InvalidPose, InvalidRecord, Storage };

// Native viewer state only. Level identifiers contain 1..8 uppercase ASCII
// letters/digits; the database key is viewer/bookmarks/<lowercase-level>.
// Schema 1 is exactly 40 bytes: OOBM magic (0..3), version 1 (4), level
// length (5), zero reserved bytes (6..7), uppercase level padded with zeros
// (8..15), LE binary32 x/y/z/yaw/pitch (16..35), and LE IEEE CRC32 of
// bytes 0..35 (36..39). Zero floats are encoded as positive zero only.
//
// [owning persistence/game thread; externally serialized] Both functions borrow
// database/level only for the call; Read returns an owned pose value. No new
// state or borrowed lifetime escapes; pose is read-only and never moved from.
// These are explicit user operations, not frame hot paths: database reads copy
// records and writes allocate bounded payload storage and perform durable I/O.
// No platform dependencies, raw struct serialization, or aliasing casts.
[[nodiscard]] std::expected<std::optional<runtime::FreeFlyPose>, InspectionBookmarkError>
ReadInspectionBookmark(persistence::SaveDatabase& database, std::string_view level) noexcept;

// Validates an existing record before replacing it with ExactRevision; absent
// records use MustBeAbsent. Identical canonical payloads do not commit. All
// database failures and exceptions (including allocation) become Storage.
[[nodiscard]] std::expected<void, InspectionBookmarkError>
WriteInspectionBookmark(persistence::SaveDatabase& database, std::string_view level,
                        const runtime::FreeFlyPose& pose) noexcept;
} // namespace omega::app
