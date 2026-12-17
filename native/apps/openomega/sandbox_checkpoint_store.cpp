#include "sandbox_checkpoint.h"

#include <string>
#include <utility>

namespace omega::app
{
namespace
{
using Error = SandboxCheckpointError;
namespace format = runtime::checkpoint;

// No user text enters a key. Keep the anonymous viewer and confirmed
// character slots outside the profile marker and inspection namespaces.
[[nodiscard]] std::optional<std::string> Key(const SandboxCheckpointContext& context)
{
    if (context.owner.profile.has_value() != context.owner.character.has_value())
        return std::nullopt;
    const auto level = format::CanonicalLevel(context.level);
    if (level.empty())
        return std::nullopt;
    std::string key = "viewer/checkpoints/";
    if (context.owner.profile)
        key += context.owner.profile->ToString() + "/" + context.owner.character->ToString();
    else
        key += "guest";
    key += '/';
    for (const char c : level)
        key.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c);
    return key;
}

[[nodiscard]] std::expected<SandboxCheckpoint, Error> Validate(
    const persistence::SaveRecord& record, const std::string_view key,
    const SandboxCheckpointContext& context) noexcept
{
    if (record.schema_version != format::kSchema || record.key != key)
        return std::unexpected(Error::InvalidRecord);
    auto payload = format::Unwrap(key, context.scene, record.value);
    const auto& alternate = context.alternate_start;
    // Only an exact second scene computed at startup can supply the old
    // marker. Neither a different key nor damaged data is recoverable here.
    const bool use_alternate = !payload && payload.error() == format::Error::Incompatible &&
        alternate && context.live.trigger_count == 1U &&
        alternate->marker.zone_id == context.live.triggers[0].zone_id;
    if (use_alternate)
        payload = format::Unwrap(key, alternate->scene, record.value);
    if (!payload)
        return std::unexpected(payload.error() == format::Error::Incompatible
            ? Error::Incompatible : Error::InvalidRecord);
    auto result = DecodeSandboxCheckpoint(context, *payload);
    if (result)
    {
        result->restored_scene = use_alternate ? alternate->scene : context.scene;
        if (use_alternate)
        {
            const bool fired = result->triggers[0].fired;
            result->triggers[0] = alternate->marker;
            result->triggers[0].fired = fired;
        }
    }
    return result;
}
} // namespace

std::expected<std::optional<SandboxCheckpoint>, SandboxCheckpointError> ReadSandboxCheckpoint(
    persistence::SaveDatabase& database, const SandboxCheckpointContext& context) noexcept
{
    try
    {
        const auto key = Key(context);
        if (!key)
            return std::unexpected(Error::InvalidState);
        const auto record = database.Read(*key);
        if (!record)
            return std::unexpected(Error::Storage);
        if (!*record)
            return std::nullopt;
        auto checkpoint = Validate(**record, *key, context);
        if (!checkpoint)
            return std::unexpected(checkpoint.error());
        return std::move(*checkpoint);
    }
    catch (...)
    {
        return std::unexpected(Error::Storage);
    }
}

std::expected<void, SandboxCheckpointError> WriteSandboxCheckpoint(
    persistence::SaveDatabase& database, const SandboxCheckpointContext& context) noexcept
{
    try
    {
        auto key = Key(context);
        if (!key)
            return std::unexpected(Error::InvalidState);
        if (context.live.restored_scene && *context.live.restored_scene != context.scene)
            return std::unexpected(Error::Incompatible);
        const auto payload = EncodeSandboxCheckpoint(context);
        if (!payload)
            return std::unexpected(payload.error());
        auto bytes = format::Wrap(*key, context.scene, *payload);
        if (!bytes)
            return std::unexpected(bytes.error() == format::Error::Storage
                ? Error::Storage : Error::InvalidState);

        const auto record = database.Read(*key);
        if (!record)
            return std::unexpected(Error::Storage);
        auto condition = persistence::SaveWriteCondition::MustBeAbsent();
        if (*record)
        {
            // Preserve a damaged, newer or incompatible save for recovery.
            const auto prior = Validate(**record, *key, context);
            if (!prior)
                return std::unexpected(prior.error());
            if ((**record).value == *bytes)
                return {};
            condition = persistence::SaveWriteCondition::ExactRevision((**record).revision);
        }
        const auto mutation = persistence::SaveMutation::Put(
            std::move(*key), format::kSchema, std::move(*bytes), condition);
        if (!database.Commit(std::span{&mutation, 1U}))
            return std::unexpected(Error::Storage);
        return {};
    }
    catch (...)
    {
        return std::unexpected(Error::Storage);
    }
}
} // namespace omega::app
