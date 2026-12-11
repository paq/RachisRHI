#pragma once

#include "Rachis/Binding.h"
#include "Rachis/Error.h"

#include <algorithm>
#include <array>
#include <optional>
#include <vector>

namespace rachis::detail
{
    // The Metal runtime shader interface uses the high-bit companion for a separate sampler.
    [[nodiscard]] constexpr std::uint32_t companionSamplerBinding(std::uint32_t binding) noexcept
    {
        return binding ^ 0x80000000U;
    }

    // The variable binding is validated in the public namespace, before synthetic samplers are added.
    [[nodiscard]] inline std::uint32_t largestLayoutBinding(const BindingLayoutDesc& desc) noexcept
    {
        const auto last = std::ranges::max_element(desc.entries, {}, &BindingLayoutEntry::binding);
        return last == desc.entries.end() ? 0U : last->binding;
    }

    struct CombinedEntry final
    {
        std::uint32_t binding;
        std::uint32_t count;
        bool immutable;
    };

    struct CombinedBindings final
    {
        std::vector<CombinedEntry> entries;

        [[nodiscard]] Status expandLayout(std::span<const BindingLayoutEntry>& layout,
                                          std::vector<BindingLayoutEntry>& expanded)
        {
            if (std::ranges::none_of(
                    layout, [](const auto& entry) { return entry.type == BindingType::combinedTextureSampler; }))
                return {};
            for (auto entry : layout)
            {
                if (entry.type != BindingType::combinedTextureSampler)
                {
                    expanded.push_back(entry);
                    continue;
                }
                if (entry.count == unboundedBindingCount)
                    return std::unexpected(Error{ErrorCode::unsupported,
                                                 0,
                                                 "This backend requires bounded combined texture and sampler arrays."});
                const auto companion = companionSamplerBinding(entry.binding);
                if (std::ranges::find(layout, companion, &BindingLayoutEntry::binding) != layout.end())
                    return std::unexpected(
                        Error{ErrorCode::invalidArgument,
                              0,
                              "The combined sampler's companion binding collides with an explicit layout entry."});
                entries.push_back({entry.binding, entry.count, !entry.immutableSamplers.empty()});
                auto sampler = entry;
                sampler.type = BindingType::sampler;
                sampler.binding = companion;
                entry.type = BindingType::sampledTexture;
                entry.immutableSamplers = {};
                expanded.push_back(entry);
                expanded.push_back(sampler);
            }
            layout = expanded;
            return {};
        }

        [[nodiscard]] Status expandWrites(std::span<const BindingWrite>& writes,
                                          std::optional<std::vector<BindingWrite>>& scratch) const
        {
            if (entries.empty())
                return {};
            auto& expanded = scratch.emplace();
            for (const auto& write : writes)
            {
                const auto entry = std::ranges::find(entries, write.binding, &CombinedEntry::binding);
                if (entry == entries.end())
                {
                    if (std::ranges::find(entries, companionSamplerBinding(write.binding), &CombinedEntry::binding) !=
                        entries.end())
                        return std::unexpected(Error{ErrorCode::invalidArgument,
                                                     0,
                                                     "A combined sampler must be written through its layout binding."});
                    expanded.push_back(write);
                    continue;
                }
                const auto companion = companionSamplerBinding(write.binding);
                if (std::holds_alternative<std::monostate>(write.resource))
                {
                    expanded.push_back(write);
                    if (!entry->immutable)
                        expanded.push_back({.binding = companion, .arrayElement = write.arrayElement});
                    continue;
                }
                const auto* pair = std::get_if<CombinedTextureSampler>(&write.resource);
                const auto* view = std::get_if<TextureViewHandle>(&write.resource);
                if ((!pair && !view) || (!entry->immutable && (!pair || !pair->sampler)) ||
                    (entry->immutable && pair && pair->sampler))
                    return std::unexpected(Error{ErrorCode::invalidArgument,
                                                 0,
                                                 "A combined binding requires a sampled view and exactly one sampler "
                                                 "supplied by the layout or write."});
                expanded.push_back({.binding = write.binding,
                                    .arrayElement = write.arrayElement,
                                    .resource = pair ? pair->view : *view});
                if (!entry->immutable)
                    expanded.push_back(
                        {.binding = companion, .arrayElement = write.arrayElement, .resource = pair->sampler});
            }
            writes = expanded;
            return {};
        }

        void restorePoolCounts(std::array<std::uint32_t, bindingTypeCount>& counts) const noexcept
        {
            for (const auto& entry : entries)
            {
                counts[static_cast<std::size_t>(BindingType::sampledTexture)] -= entry.count;
                counts[static_cast<std::size_t>(BindingType::sampler)] -= entry.count;
                counts[static_cast<std::size_t>(BindingType::combinedTextureSampler)] += entry.count;
            }
        }
    };
} // namespace rachis::detail
