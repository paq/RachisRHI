#pragma once

#include "Internal/DxilResourceRanges.h"
#include "Internal/StageLinkage.h"
#include "Rachis/Error.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rachis::d3d12::dxil
{

    enum class SignaturePart : std::uint8_t
    {
        input,
        output,
        primitiveOutput,
    };

    struct SignatureVariable final
    {
        detail::StageInterfaceVariable variable;
        std::uint32_t stream = 0;
    };

    namespace signature_detail
    {

        [[nodiscard]] constexpr std::uint32_t fourCC(char a, char b, char c, char d) noexcept
        {
            return static_cast<std::uint32_t>(static_cast<unsigned char>(a)) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(b)) << 8U) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << 16U) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(d)) << 24U);
        }

        [[nodiscard]] inline std::uint32_t readU32(std::span<const std::byte> bytes, std::size_t offset) noexcept
        {
            std::uint32_t value = 0;
            std::memcpy(&value, bytes.data() + offset, sizeof(value));
            return value;
        }

        [[nodiscard]] inline std::uint8_t readU8(std::span<const std::byte> bytes, std::size_t offset) noexcept
        {
            return std::to_integer<std::uint8_t>(bytes[offset]);
        }

        [[nodiscard]] constexpr std::optional<detail::StageComponentType> componentType(std::uint32_t type) noexcept
        {
            switch (type)
            {
            case 1:
                return detail::StageComponentType::uint32;
            case 2:
                return detail::StageComponentType::sint32;
            case 3:
                return detail::StageComponentType::float32;
            case 4:
                return detail::StageComponentType::uint16;
            case 5:
                return detail::StageComponentType::sint16;
            case 6:
                return detail::StageComponentType::float16;
            case 7:
                return detail::StageComponentType::uint64;
            case 8:
                return detail::StageComponentType::sint64;
            case 9:
                return detail::StageComponentType::float64;
            default:
                return std::nullopt;
            }
        }

        [[nodiscard]] inline Error malformed(std::string_view what)
        {
            return Error{ErrorCode::invalidArgument, 0, "The shader's DXIL container " + std::string(what) + "."};
        }

        class Cursor final
        {
        public:
            explicit Cursor(std::span<const std::byte> bytes) noexcept : bytes_(bytes)
            {
            }

            [[nodiscard]] std::optional<std::uint32_t> u32() noexcept
            {
                if (bytes_.size() - offset_ < sizeof(std::uint32_t))
                {
                    return std::nullopt;
                }
                const auto value = readU32(bytes_, offset_);
                offset_ += sizeof(std::uint32_t);
                return value;
            }

            [[nodiscard]] std::optional<std::span<const std::byte>> take(std::uint64_t size) noexcept
            {
                if (size > bytes_.size() - offset_)
                {
                    return std::nullopt;
                }
                const auto taken = bytes_.subspan(offset_, static_cast<std::size_t>(size));
                offset_ += static_cast<std::size_t>(size);
                return taken;
            }

        private:
            std::span<const std::byte> bytes_;
            std::size_t offset_ = 0;
        };

        inline constexpr std::size_t runtimeInfo1Size = 36;
        inline constexpr std::size_t inputCountOffset = 28;
        inline constexpr std::size_t signatureElement0Size = 16;
        inline constexpr std::uint8_t arbitrarySemantic = 0;

        [[nodiscard]] inline Result<std::optional<std::span<const std::byte>>> findPart(
            std::span<const std::byte> container, std::uint32_t wanted)
        {
            constexpr std::size_t headerSize = 32;
            if (container.size() < headerSize || readU32(container, 0) != fourCC('D', 'X', 'B', 'C'))
            {
                return std::unexpected(malformed("has no DXBC header"));
            }
            const auto containerSize = readU32(container, 24);
            const auto partCount = readU32(container, 28);
            if (containerSize > container.size() || containerSize < headerSize ||
                partCount > (containerSize - headerSize) / sizeof(std::uint32_t))
            {
                return std::unexpected(malformed("has an invalid size or part count"));
            }
            const auto bytes = container.first(containerSize);
            for (std::uint32_t index = 0; index < partCount; ++index)
            {
                const auto partOffset = readU32(bytes, headerSize + index * sizeof(std::uint32_t));
                if (partOffset > bytes.size() || bytes.size() - partOffset < 8)
                {
                    return std::unexpected(malformed("has a part outside the container"));
                }
                const auto partSize = readU32(bytes, partOffset + 4);
                if (partSize > bytes.size() - partOffset - 8)
                {
                    return std::unexpected(malformed("has a part that runs past the container"));
                }
                if (readU32(bytes, partOffset) == wanted)
                {
                    return std::optional{bytes.subspan(partOffset + 8, partSize)};
                }
            }
            return std::optional<std::span<const std::byte>>{};
        }

        [[nodiscard]] inline std::string_view cStringAt(std::span<const std::byte> table, std::uint32_t offset) noexcept
        {
            if (offset >= table.size())
            {
                return {};
            }
            const auto* begin = reinterpret_cast<const char*>(table.data()) + offset;
            const auto available = table.size() - offset;
            const auto* end = static_cast<const char*>(std::memchr(begin, '\0', available));
            return std::string_view(begin, end != nullptr ? static_cast<std::size_t>(end - begin) : available);
        }

        struct InputReadMask final
        {
            std::string_view name;
            std::uint32_t index = 0;
            std::uint8_t read = 0;
        };

        [[nodiscard]] inline Result<std::vector<InputReadMask>> inputReadMasks(std::span<const std::byte> container)
        {
            auto found = findPart(container, fourCC('I', 'S', 'G', '1'));
            if (!found)
            {
                return std::unexpected(std::move(found.error()));
            }
            std::vector<InputReadMask> masks;
            if (!found->has_value())
            {
                return masks;
            }
            const auto data = **found;
            constexpr std::size_t elementSize = 32;
            if (data.size() < 8)
            {
                return std::unexpected(malformed("has a truncated input signature"));
            }
            const auto count = readU32(data, 0);
            const auto offset = readU32(data, 4);
            if (offset > data.size() || count > (data.size() - offset) / elementSize)
            {
                return std::unexpected(malformed("has input signature elements outside their part"));
            }
            for (std::uint32_t element = 0; element < count; ++element)
            {
                const auto base = offset + element * elementSize;
                masks.push_back(InputReadMask{
                    .name = cStringAt(data, readU32(data, base + 4)),
                    .index = readU32(data, base + 8),
                    .read = readU8(data, base + 25),
                });
            }
            return masks;
        }

        [[nodiscard]] inline bool equalsIgnoringCase(std::string_view left, std::string_view right) noexcept
        {
            if (left.size() != right.size())
            {
                return false;
            }
            for (std::size_t index = 0; index < left.size(); ++index)
            {
                const auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 32) : ch; };
                if (lower(left[index]) != lower(right[index]))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] inline bool inputIsRead(std::span<const InputReadMask> masks,
                                              std::string_view name,
                                              std::uint32_t index) noexcept
        {
            for (const auto& mask : masks)
            {
                if (mask.index == index && equalsIgnoringCase(mask.name, name))
                {
                    return (mask.read & 0xFU) != 0;
                }
            }
            return true;
        }

    } // namespace signature_detail

    [[nodiscard]] inline bool isContainer(std::span<const std::byte> bytes) noexcept
    {
        return bytes.size() >= sizeof(std::uint32_t) &&
               signature_detail::readU32(bytes, 0) == signature_detail::fourCC('D', 'X', 'B', 'C');
    }

    namespace signature_detail
    {

        [[nodiscard]] inline Result<std::optional<std::span<const std::byte>>> runtimeInfo(
            std::span<const std::byte> container)
        {
            auto found = findPart(container, fourCC('P', 'S', 'V', '0'));
            if (!found)
            {
                return std::unexpected(std::move(found.error()));
            }
            if (!found->has_value())
            {
                return std::optional<std::span<const std::byte>>{};
            }
            Cursor cursor(**found);
            const auto infoSize = cursor.u32();
            const auto info = infoSize.has_value() ? cursor.take(*infoSize) : std::nullopt;
            if (!info.has_value())
            {
                return std::unexpected(malformed("has a truncated PSV0 runtime info"));
            }
            return std::optional{*info};
        }

    } // namespace signature_detail

    struct WaveLaneCountRange final
    {
        std::uint32_t minimum = 0;
        std::uint32_t maximum = 0;
    };

    [[nodiscard]] inline Result<std::optional<WaveLaneCountRange>> readExpectedWaveLaneCounts(
        std::span<const std::byte> container)
    {
        using namespace signature_detail;
        constexpr std::size_t runtimeInfo0Size = 24;
        constexpr std::size_t minimumWaveLaneCountOffset = 16;
        constexpr std::size_t maximumWaveLaneCountOffset = 20;
        auto info = runtimeInfo(container);
        if (!info)
        {
            return std::unexpected(std::move(info.error()));
        }
        if (!info->has_value() || (*info)->size() < runtimeInfo0Size)
        {
            return std::optional<WaveLaneCountRange>{};
        }
        const WaveLaneCountRange range{
            .minimum = readU32(**info, minimumWaveLaneCountOffset),
            .maximum = readU32(**info, maximumWaveLaneCountOffset),
        };
        if (range.minimum == 0)
        {
            return std::optional<WaveLaneCountRange>{};
        }
        return std::optional{range};
    }

    struct ThreadGroupSize final
    {
        std::uint32_t x = 0;
        std::uint32_t y = 0;
        std::uint32_t z = 0;

        [[nodiscard]] friend constexpr bool operator==(const ThreadGroupSize&,
                                                       const ThreadGroupSize&) noexcept = default;
    };

    [[nodiscard]] inline Result<std::optional<ThreadGroupSize>> readThreadGroupSize(
        std::span<const std::byte> container)
    {
        using namespace signature_detail;
        constexpr std::size_t runtimeInfo2Size = 48;
        constexpr std::size_t numThreadsOffset = 36;
        auto info = runtimeInfo(container);
        if (!info)
        {
            return std::unexpected(std::move(info.error()));
        }
        if (!info->has_value() || (*info)->size() < runtimeInfo2Size)
        {
            return std::optional<ThreadGroupSize>{};
        }
        const ThreadGroupSize size{
            .x = readU32(**info, numThreadsOffset),
            .y = readU32(**info, numThreadsOffset + 4),
            .z = readU32(**info, numThreadsOffset + 8),
        };
        if (size.x == 0 || size.y == 0 || size.z == 0)
        {
            return std::optional<ThreadGroupSize>{};
        }
        return std::optional{size};
    }

    [[nodiscard]] inline Status validateComputeWaveSize(std::span<const std::byte> container,
                                                        std::uint32_t requiredSize,
                                                        const std::optional<ThreadGroupSize>& interfaceWorkgroup,
                                                        WaveLaneCountRange device)
    {
        if (requiredSize == 0 && !isContainer(container))
        {
            return {};
        }
        auto declared = readExpectedWaveLaneCounts(container);
        if (!declared)
        {
            return std::unexpected(std::move(declared.error()));
        }
        if (requiredSize == 0)
        {
            if (declared->has_value() &&
                ((*declared)->maximum < device.minimum || (*declared)->minimum > device.maximum))
            {
                return std::unexpected(Error{
                    ErrorCode::unsupported,
                    0,
                    "The compute shader's [WaveSize] range does not overlap this device's subgroup size range.",
                });
            }
            return {};
        }
        if (!declared->has_value() || (*declared)->minimum != requiredSize || (*declared)->maximum != requiredSize)
        {
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "On Direct3D 12, a compute pipeline that requires a subgroup size needs a shader that declares "
                "[WaveSize] with that size.",
            });
        }
        if (requiredSize < device.minimum || requiredSize > device.maximum)
        {
            return std::unexpected(Error{
                ErrorCode::unsupported,
                0,
                "The compute shader's [WaveSize] is outside this device's subgroup size range.",
            });
        }
        auto threads = readThreadGroupSize(container);
        if (!threads)
        {
            return std::unexpected(std::move(threads.error()));
        }
        if (!threads->has_value())
        {
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "On Direct3D 12, a compute pipeline that requires a subgroup size needs DXIL whose PSV0 runtime "
                "info records the [numthreads] size.",
            });
        }
        if (interfaceWorkgroup.has_value() && *interfaceWorkgroup != **threads)
        {
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "The shader interface's workgroup size does not match the [numthreads] size in the DXIL.",
            });
        }
        if ((*threads)->x % requiredSize != 0)
        {
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "A compute pipeline that requires a subgroup size needs a [numthreads] width that is a multiple of "
                "that size.",
            });
        }
        return {};
    }

    [[nodiscard]] inline Result<std::optional<std::vector<SignatureVariable>>> readStageSignature(
        std::span<const std::byte> container, SignaturePart part)
    {
        using namespace signature_detail;
        auto found = findPart(container, fourCC('P', 'S', 'V', '0'));
        if (!found)
        {
            return std::unexpected(std::move(found.error()));
        }
        if (!found->has_value())
        {
            return std::optional<std::vector<SignatureVariable>>{};
        }
        Cursor cursor(**found);
        const auto infoSize = cursor.u32();
        const auto info = infoSize.has_value() ? cursor.take(*infoSize) : std::nullopt;
        if (!info.has_value())
        {
            return std::unexpected(malformed("has a truncated PSV0 runtime info"));
        }
        if (info->size() < runtimeInfo1Size)
        {
            return std::optional<std::vector<SignatureVariable>>{};
        }
        const std::uint32_t inputs = readU8(*info, inputCountOffset);
        const std::uint32_t outputs = readU8(*info, inputCountOffset + 1);
        const std::uint32_t primitives = readU8(*info, inputCountOffset + 2);

        const auto resources = cursor.u32();
        if (!resources.has_value())
        {
            return std::unexpected(malformed("has a truncated PSV0 resource table"));
        }
        if (*resources != 0)
        {
            const auto bindSize = cursor.u32();
            if (!bindSize.has_value() || !cursor.take(std::uint64_t{*bindSize} * *resources).has_value())
            {
                return std::unexpected(malformed("has a truncated PSV0 resource table"));
            }
        }
        const auto stringSize = cursor.u32();
        const auto strings = stringSize.has_value() ? cursor.take(*stringSize) : std::nullopt;
        const auto indexCount = strings.has_value() ? cursor.u32() : std::nullopt;
        const auto indices =
            indexCount.has_value() ? cursor.take(std::uint64_t{*indexCount} * sizeof(std::uint32_t)) : std::nullopt;
        if (!indices.has_value())
        {
            return std::unexpected(malformed("has truncated PSV0 string or semantic index tables"));
        }
        std::vector<SignatureVariable> variables;
        if (inputs + outputs + primitives == 0)
        {
            return std::optional{std::move(variables)};
        }
        const auto elementSize = cursor.u32();
        if (!elementSize.has_value() || *elementSize < signatureElement0Size)
        {
            return std::unexpected(malformed("has an unknown PSV0 signature element size"));
        }
        std::vector<InputReadMask> readMasks;
        if (part == SignaturePart::input)
        {
            auto masks = inputReadMasks(container);
            if (!masks)
            {
                return std::unexpected(std::move(masks.error()));
            }
            readMasks = std::move(*masks);
        }
        const auto skipped = part == SignaturePart::input    ? 0U
                             : part == SignaturePart::output ? inputs
                                                             : inputs + outputs;
        const auto count = part == SignaturePart::input ? inputs : part == SignaturePart::output ? outputs : primitives;
        if (!cursor.take(std::uint64_t{*elementSize} * skipped).has_value())
        {
            return std::unexpected(malformed("has truncated PSV0 signature elements"));
        }
        std::uint32_t location = 0;
        for (std::uint32_t index = 0; index < count; ++index)
        {
            const auto element = cursor.take(*elementSize);
            if (!element.has_value())
            {
                return std::unexpected(malformed("has truncated PSV0 signature elements"));
            }
            const auto rows = readU8(*element, 8);
            const auto columns = static_cast<std::uint32_t>(readU8(*element, 10) & 0xFU);
            const auto kind = readU8(*element, 11);
            const auto type = componentType(readU8(*element, 12));
            const auto stream = static_cast<std::uint32_t>((readU8(*element, 14) >> 4U) & 0x3U);
            if (kind != arbitrarySemantic || !type.has_value() || rows == 0 || columns == 0 ||
                columns > detail::stageComponentsPerLocation)
            {
                continue;
            }
            const auto name = cStringAt(*strings, readU32(*element, 0));
            const auto firstIndex = readU32(*element, 4);
            for (std::uint32_t row = 0; row < rows; ++row)
            {
                const auto semanticIndex = firstIndex + row < *indexCount
                                               ? readU32(*indices, (firstIndex + row) * sizeof(std::uint32_t))
                                               : row;
                if (part == SignaturePart::input && !inputIsRead(readMasks, name, semanticIndex))
                {
                    ++location;
                    continue;
                }
                variables.push_back(SignatureVariable{
                    .variable =
                        detail::StageInterfaceVariable{
                            .location = location++,
                            .firstComponent = 0,
                            .componentCount = columns,
                            .componentType = *type,
                        },
                    .stream = stream,
                });
            }
        }
        return std::optional{std::move(variables)};
    }

    [[nodiscard]] inline Result<std::optional<bool>> bindsConstantBuffer(std::span<const std::byte> container,
                                                                         std::uint32_t shaderRegister,
                                                                         std::uint32_t registerSpace)
    {
        using namespace signature_detail;
        constexpr std::uint32_t constantBufferType = 2;
        constexpr std::size_t bindInfo0Size = 16;
        auto found = findPart(container, fourCC('P', 'S', 'V', '0'));
        if (!found)
        {
            return std::unexpected(std::move(found.error()));
        }
        if (!found->has_value())
        {
            return std::optional<bool>{};
        }
        Cursor cursor(**found);
        const auto infoSize = cursor.u32();
        if (!infoSize.has_value() || !cursor.take(*infoSize).has_value())
        {
            return std::unexpected(malformed("has a truncated PSV0 runtime info"));
        }
        const auto resources = cursor.u32();
        if (!resources.has_value())
        {
            return std::unexpected(malformed("has a truncated PSV0 resource table"));
        }
        if (*resources == 0)
        {
            return std::optional{false};
        }
        const auto bindSize = cursor.u32();
        if (!bindSize.has_value() || *bindSize < bindInfo0Size)
        {
            return std::unexpected(malformed("has an unknown PSV0 resource record size"));
        }
        const auto table = cursor.take(std::uint64_t{*bindSize} * *resources);
        if (!table.has_value())
        {
            return std::unexpected(malformed("has a truncated PSV0 resource table"));
        }
        for (std::uint32_t index = 0; index < *resources; ++index)
        {
            const auto record = table->subspan(std::size_t{index} * *bindSize, *bindSize);
            const auto type = readU32(record, 0);
            const auto space = readU32(record, 4);
            const auto lowerBound = readU32(record, 8);
            const auto upperBound = readU32(record, 12);
            if (type == constantBufferType && space == registerSpace && lowerBound <= shaderRegister &&
                shaderRegister <= upperBound)
            {
                return std::optional{true};
            }
        }
        return std::optional{false};
    }

    namespace signature_detail
    {

        inline constexpr std::uint32_t runtimeDataVersion = 0x10;
        inline constexpr std::uint32_t runtimeDataStringPart = 1;
        inline constexpr std::uint32_t runtimeDataIndexPart = 2;
        inline constexpr std::uint32_t runtimeDataResourcePart = 3;
        inline constexpr std::uint32_t runtimeDataFunctionPart = 4;
        inline constexpr std::uint32_t runtimeDataNullReference = 0xFFFFFFFFU;
        inline constexpr std::uint32_t libraryFunctionKind = 6;
        inline constexpr std::uint32_t constantBufferResourceClass = 2;
        inline constexpr std::size_t runtimeDataResourceSize = 24;
        inline constexpr std::size_t runtimeDataFunctionSize = 20;

        struct RuntimeDataTable final
        {
            std::span<const std::byte> records;
            std::uint32_t count = 0;
            std::uint32_t stride = 0;

            [[nodiscard]] std::span<const std::byte> record(std::uint32_t index) const noexcept
            {
                return records.subspan(std::size_t{index} * stride, stride);
            }
        };

        struct RuntimeData final
        {
            std::span<const std::byte> strings;
            std::span<const std::byte> indices;
            RuntimeDataTable resources;
            RuntimeDataTable functions;
        };

        [[nodiscard]] inline Result<RuntimeDataTable> runtimeDataTable(std::span<const std::byte> part,
                                                                       std::size_t minimumStride)
        {
            Cursor cursor(part);
            const auto count = cursor.u32();
            const auto stride = cursor.u32();
            const auto records =
                count.has_value() && stride.has_value() ? cursor.take(std::uint64_t{*count} * *stride) : std::nullopt;
            if (!records.has_value() || (*count != 0 && *stride < minimumStride))
            {
                return std::unexpected(malformed("has a truncated or unknown RDAT record table"));
            }
            return RuntimeDataTable{.records = *records, .count = *count, .stride = *stride};
        }

        [[nodiscard]] inline Result<std::optional<RuntimeData>> runtimeData(std::span<const std::byte> container)
        {
            auto found = findPart(container, fourCC('R', 'D', 'A', 'T'));
            if (!found)
            {
                return std::unexpected(std::move(found.error()));
            }
            if (!found->has_value())
            {
                return std::optional<RuntimeData>{};
            }
            const auto part = **found;
            Cursor cursor(part);
            const auto version = cursor.u32();
            const auto count = cursor.u32();
            if (!version.has_value() || !count.has_value() || *version != runtimeDataVersion)
            {
                return std::unexpected(malformed("has an unknown RDAT version"));
            }
            const auto offsets = cursor.take(std::uint64_t{*count} * sizeof(std::uint32_t));
            if (!offsets.has_value())
            {
                return std::unexpected(malformed("has a truncated RDAT part table"));
            }
            RuntimeData data;
            for (std::uint32_t index = 0; index < *count; ++index)
            {
                const auto offset = readU32(*offsets, std::size_t{index} * sizeof(std::uint32_t));
                if (offset > part.size() || part.size() - offset < 8)
                {
                    return std::unexpected(malformed("has an RDAT part outside its RDAT data"));
                }
                const auto size = readU32(part, offset + 4);
                if (size > part.size() - offset - 8)
                {
                    return std::unexpected(malformed("has an RDAT part that runs past its RDAT data"));
                }
                const auto body = part.subspan(offset + 8, size);
                switch (readU32(part, offset))
                {
                case runtimeDataStringPart:
                    data.strings = body;
                    break;
                case runtimeDataIndexPart:
                    data.indices = body;
                    break;
                case runtimeDataResourcePart:
                case runtimeDataFunctionPart: {
                    const bool resources = readU32(part, offset) == runtimeDataResourcePart;
                    auto table = runtimeDataTable(body, resources ? runtimeDataResourceSize : runtimeDataFunctionSize);
                    if (!table)
                    {
                        return std::unexpected(std::move(table.error()));
                    }
                    (resources ? data.resources : data.functions) = *table;
                    break;
                }
                default:
                    break;
                }
            }
            return std::optional{data};
        }

        [[nodiscard]] inline bool runtimeDataResourceBinds(std::span<const std::byte> record,
                                                           std::uint32_t shaderRegister,
                                                           std::uint32_t registerSpace) noexcept
        {
            return readU32(record, 0) == constantBufferResourceClass && readU32(record, 12) == registerSpace &&
                   readU32(record, 16) <= shaderRegister && shaderRegister <= readU32(record, 20);
        }

        [[nodiscard]] inline Result<bool> runtimeDataResourceListBinds(const RuntimeData& data,
                                                                       std::uint32_t reference,
                                                                       std::uint32_t shaderRegister,
                                                                       std::uint32_t registerSpace)
        {
            if (reference == runtimeDataNullReference)
            {
                return false;
            }
            const auto words = data.indices.size() / sizeof(std::uint32_t);
            const auto count = reference < words ? readU32(data.indices, std::size_t{reference} * 4) : 0U;
            if (reference >= words || count > words - reference - 1)
            {
                return std::unexpected(malformed("has an RDAT resource list outside its index table"));
            }
            for (std::uint32_t element = 0; element < count; ++element)
            {
                const auto resource = readU32(data.indices, (std::size_t{reference} + 1 + element) * 4);
                if (resource >= data.resources.count)
                {
                    return std::unexpected(malformed("has an RDAT resource list naming a missing resource"));
                }
                if (runtimeDataResourceBinds(data.resources.record(resource), shaderRegister, registerSpace))
                {
                    return true;
                }
            }
            return false;
        }

    } // namespace signature_detail

    [[nodiscard]] inline Result<std::vector<dxil_resources::DxilResourceRange>> entryResourceRanges(
        std::span<const std::byte> bytecode, std::string_view entryPoint)
    {
        using namespace signature_detail;
        auto part = findPart(bytecode, fourCC('P', 'S', 'V', '0'));
        if (!part)
            return std::unexpected(std::move(part.error()));
        if (part->has_value())
        {
            auto ranges = dxil_resources::dxilResourceRanges(bytecode);
            if (!ranges)
                return std::unexpected(Error{ErrorCode::invalidArgument, 0, std::move(ranges.error())});
            return std::move(*ranges);
        }
        auto library = runtimeData(bytecode);
        if (!library)
            return std::unexpected(std::move(library.error()));
        std::vector<dxil_resources::DxilResourceRange> ranges;
        if (!library->has_value())
            return ranges;
        const auto& data = **library;
        for (std::uint32_t i = 0; i < data.functions.count; ++i)
        {
            const auto function = data.functions.record(i);
            if (entryPoint != cStringAt(data.strings, readU32(function, 0)) &&
                entryPoint != cStringAt(data.strings, readU32(function, 4)))
                continue;
            const auto reference = readU32(function, 8);
            if (reference == runtimeDataNullReference)
                continue;
            const auto words = data.indices.size() / 4;
            if (reference >= words)
                return std::unexpected(malformed("has an invalid RDAT function resource list"));
            const auto count = readU32(data.indices, std::size_t{reference} * 4);
            if (count > words - reference - 1)
                return std::unexpected(malformed("has a truncated RDAT function resource list"));
            for (std::uint32_t j = 0; j < count; ++j)
            {
                const auto id = readU32(data.indices, (std::size_t{reference} + 1 + j) * 4);
                if (id >= data.resources.count)
                    return std::unexpected(malformed("has an invalid RDAT resource index"));
                const auto resource = data.resources.record(id);
                const auto cls = readU32(resource, 0);
                const auto kind = readU32(resource, 4);
                std::uint32_t type = 0;
                switch (cls)
                {
                case 0:
                    type = kind == 11 ? 4U : kind == 12 ? 5U : 3U;
                    break;
                case 1:
                    type = kind == 11 ? 7U : kind == 12 ? 8U : 6U;
                    break;
                case 2:
                    type = dxil_resources::dxilConstantBufferType;
                    break;
                case 3:
                    type = dxil_resources::dxilSamplerType;
                    break;
                default:
                    return std::unexpected(malformed("has an unknown RDAT resource class"));
                }
                ranges.push_back({type, readU32(resource, 12), readU32(resource, 16), readU32(resource, 20), kind});
            }
        }
        return ranges;
    }

    [[nodiscard]] inline Result<std::optional<bool>> libraryBindsConstantBuffer(std::span<const std::byte> container,
                                                                                std::string_view entryPoint,
                                                                                std::uint32_t shaderRegister,
                                                                                std::uint32_t registerSpace)
    {
        using namespace signature_detail;
        auto data = runtimeData(container);
        if (!data)
        {
            return std::unexpected(std::move(data.error()));
        }
        if (!data->has_value())
        {
            return std::optional<bool>{};
        }
        const auto& runtime = **data;
        bool entryFound = false;
        for (std::uint32_t function = 0; function < runtime.functions.count; ++function)
        {
            const auto record = runtime.functions.record(function);
            const bool entry = !entryPoint.empty() && (cStringAt(runtime.strings, readU32(record, 0)) == entryPoint ||
                                                       cStringAt(runtime.strings, readU32(record, 4)) == entryPoint);
            if (!entry && readU32(record, 16) != libraryFunctionKind)
            {
                continue;
            }
            entryFound = entryFound || entry;
            auto binds = runtimeDataResourceListBinds(runtime, readU32(record, 8), shaderRegister, registerSpace);
            if (!binds)
            {
                return std::unexpected(std::move(binds.error()));
            }
            if (*binds)
            {
                return std::optional{true};
            }
        }
        if (entryFound)
        {
            return std::optional{false};
        }
        for (std::uint32_t resource = 0; resource < runtime.resources.count; ++resource)
        {
            if (runtimeDataResourceBinds(runtime.resources.record(resource), shaderRegister, registerSpace))
            {
                return std::optional{true};
            }
        }
        return std::optional{false};
    }

    [[nodiscard]] inline Status validateDrawIndexDeclaration(std::span<const std::byte> container,
                                                             std::uint32_t shaderRegister,
                                                             std::uint32_t registerSpace,
                                                             bool declared,
                                                             std::string_view entryPoint = {})
    {
        if (!declared && !isContainer(container))
        {
            return {};
        }
        auto binds = bindsConstantBuffer(container, shaderRegister, registerSpace);
        if (!binds)
        {
            return std::unexpected(std::move(binds.error()));
        }
        if (!binds->has_value())
        {
            binds = libraryBindsConstantBuffer(container, entryPoint, shaderRegister, registerSpace);
            if (!binds)
            {
                return std::unexpected(std::move(binds.error()));
            }
        }
        if (!binds->has_value())
        {
            if (!declared)
            {
                auto program = signature_detail::findPart(container, signature_detail::fourCC('D', 'X', 'I', 'L'));
                if (!program)
                {
                    return std::unexpected(std::move(program.error()));
                }
                if (program->has_value())
                {
                    return std::unexpected(Error{
                        ErrorCode::invalidArgument,
                        0,
                        "The DXIL container has neither a PSV0 nor an RDAT part, so its draw-index read cannot be "
                        "checked.",
                    });
                }
                return {};
            }
            return std::unexpected(Error{
                ErrorCode::invalidArgument,
                0,
                "The shader interface declares the draw index, but the bytecode has no PSV0 or RDAT resource table "
                "that shows its constant buffer at register b0, space5.",
            });
        }
        if (**binds == declared)
        {
            return {};
        }
        return std::unexpected(Error{
            ErrorCode::invalidArgument,
            0,
            declared ? "The shader interface declares the draw index, but the DXIL binds no constant buffer at "
                       "register b0, space5."
                     : "The DXIL binds the draw-index constant buffer at register b0, space5, but the shader "
                       "interface does not declare the draw index.",
        });
    }

    // Checks that the declared vertex input locations cover every TEXCOORD<n> input the vertex shader's input
    // signature reads. The compiler keeps unread inputs in the signature with an empty read mask; those need not be
    // declared, as on the other backends, whose compilers strip them.
    [[nodiscard]] inline Status validateVertexInputDeclaration(std::span<const std::byte> container,
                                                               std::span<const std::uint32_t> declaredLocations)
    {
        using namespace signature_detail;
        if (!isContainer(container))
        {
            return {};
        }
        auto masks = inputReadMasks(container);
        if (!masks)
        {
            return std::unexpected(std::move(masks.error()));
        }
        for (const auto& mask : *masks)
        {
            if ((mask.read & 0xFU) == 0 || !equalsIgnoringCase(mask.name, "TEXCOORD"))
            {
                continue;
            }
            if (std::find(declaredLocations.begin(), declaredLocations.end(), mask.index) == declaredLocations.end())
            {
                return std::unexpected(Error{
                    ErrorCode::invalidArgument,
                    0,
                    "Declared vertex input locations omit a TEXCOORD input the DXIL vertex shader reads.",
                });
            }
        }
        return {};
    }

} // namespace rachis::d3d12::dxil
