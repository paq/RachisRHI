#pragma once

#include <cstring>
#include <memory_resource>
#include <new>
#include <span>
#include <type_traits>
#include <volk.h>

namespace rachis::vulkan
{
    class VulkanCommandBuffer;
    class VulkanGraphicsEncoder;
    struct VulkanRenderingScope;

    // Dynamic rendering takes its store operations at begin. Keep a mutable discard segment's
    // commands until its end tells us whether the attachments must survive a shading-rate split.
    class VulkanRenderCommands final
    {
    public:
        VulkanRenderCommands(const VulkanGraphicsEncoder& encoder,
                             VulkanCommandBuffer& command,
                             VulkanRenderingScope& scope) noexcept
            : encoder_(encoder), command_(command), scope_(scope)
        {
        }

        void replay(VkCommandBuffer command) noexcept
        {
            for (auto* node = first_; node; node = node->next)
                node->run(node, command);
            first_ = nullptr;
            last_ = nullptr;
            storage_.release();
        }

        template<class F, class... Args>
        static void emit(VulkanRenderCommands* pending, VkCommandBuffer command, F function, Args... args) noexcept
        {
            if (pending)
            {
                try
                {
                    pending->append([function, ... values = argument(&pending->storage_, args)](VkCommandBuffer cb) {
                        function(cb, values...);
                    });
                    return;
                }
                catch (const std::bad_alloc&)
                {
                    // Keep previously accepted commands and continue directly in a preserving pass.
                    pending->beginPreserving();
                }
            }
            function(command, argument(nullptr, args)...);
        }

    private:
        void beginPreserving() noexcept;

        struct Node
        {
            Node* next;
            void (*run)(Node*, VkCommandBuffer);
        };
        template<class F>
        void append(F action)
        {
            static_assert(std::is_trivially_destructible_v<F>);
            struct Command : Node
            {
                F action;
            };
            auto* node = new (storage_.allocate(sizeof(Command), alignof(Command)))
                Command{{nullptr, [](Node* n, VkCommandBuffer cb) { static_cast<Command*>(n)->action(cb); }}, action};
            if (last_)
                last_->next = node;
            else
                first_ = node;
            last_ = node;
        }
        template<class T>
        static T argument(std::pmr::memory_resource*, T value) noexcept
        {
            // Vulkan handles can be pointers to incomplete types. Pointer payloads must be spans.
            static_assert(!std::is_pointer_v<T> || !requires { sizeof(std::remove_pointer_t<T>); });
            return value;
        }
        template<class T, std::size_t N>
        static const T* argument(std::pmr::memory_resource* storage, std::span<T, N> values)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            if (!storage || values.empty())
                return values.empty() ? nullptr : values.data();
            return static_cast<const T*>(
                std::memcpy(storage->allocate(values.size_bytes(), alignof(T)), values.data(), values.size_bytes()));
        }

        std::pmr::monotonic_buffer_resource storage_;
        Node* first_ = nullptr;
        Node* last_ = nullptr;
        const VulkanGraphicsEncoder& encoder_;
        VulkanCommandBuffer& command_;
        VulkanRenderingScope& scope_;
    };
} // namespace rachis::vulkan
