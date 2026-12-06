// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <contracts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/as_awaitable.hpp"
#include "esp_execution/completion_signatures.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/support/allocator.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/completion_storage.hpp"

namespace esp::execution::support {

template <class Env>
concept has_error_types = requires {
    typename Env::error_types;
    requires is_completion_signatures<typename Env::error_types>;
    requires all_completion_signatures_satisfy_v<typename Env::error_types, []<class Signature> {
        return completion_signature_matches_tag_v<Signature, set_error_t>;
    }>;
};

template <class Env>
concept valid_error_types_env = (!requires { typename Env::error_types; }) || has_error_types<Env>;

template <class Env> consteval auto error_signatures_for() {
    if constexpr (has_error_types<Env>) {
        return std::type_identity<typename Env::error_types>{};
    } else {
        return std::type_identity<completion_signatures<set_error_t(std::exception_ptr)>>{};
    }
}

template <class Env> using error_signatures_t = decltype(error_signatures_for<Env>())::type;

template <class Env>
concept valid_allocator_env =
    (!requires { typename Env::allocator_type; }) || simple_allocator<typename Env::allocator_type>;

template <class Env> consteval auto allocator_type_for() {
    if constexpr (requires { typename Env::allocator_type; }) {
        return std::type_identity<typename Env::allocator_type>{};
    } else {
        return std::type_identity<std::allocator<std::byte>>{};
    }
}

template <class Env> using allocator_type_t = decltype(allocator_type_for<Env>())::type;

template <class ErrorList, class Error> inline constexpr bool contains_error_v = false;

template <class... Signatures, class Error>
inline constexpr bool contains_error_v<completion_signatures<Signatures...>, Error> =
    (std::same_as<Signatures, set_error_t(Error)> || ...);

struct stopped_tag {};

template <class Error> struct error_box {
    Error error;
};

template <class ErrorList, class... ExtraAlternatives>
using coroutine_outcome_t = concat_unique_into_t<
    std::variant, type_list<std::monostate, stopped_tag, ExtraAlternatives...>,
    completion_storage_t<ErrorList, []<class Tag, class Error>
                             requires std::same_as<Tag, set_error_t>
                         { return std::type_identity<error_box<std::decay_t<Error>>>{}; }>>;

namespace detail {

struct resume_token {};

// C++26 [task.promise] p14: rebind frame allocator to blocks aligned to
// __STDCPP_DEFAULT_NEW_ALIGNMENT__ so stateful resources (e.g. pmr) never return
// under-aligned storage for coroutine frames.
struct alignas(__STDCPP_DEFAULT_NEW_ALIGNMENT__) aligned_frame_block {
    std::byte storage[__STDCPP_DEFAULT_NEW_ALIGNMENT__];
};

// Frame allocator footer placed right after the coroutine frame so operator delete
// can dispatch to either global ::operator delete or the coroutine's custom allocator.
using deallocate_fn = void (*)(void*, std::size_t) noexcept;

constexpr auto align_up(std::size_t offset, std::size_t alignment) noexcept -> std::size_t {
    return (offset + alignment - 1U) & ~(alignment - 1U);
}

constexpr auto block_count_for(std::size_t total_bytes) noexcept -> std::size_t {
    return (total_bytes + sizeof(aligned_frame_block) - 1U) / sizeof(aligned_frame_block);
}

template <class Alloc>
using frame_block_alloc_t =
    std::allocator_traits<std::remove_cvref_t<Alloc>>::template rebind_alloc<aligned_frame_block>;

template <class Alloc>
concept raw_pointer_frame_allocator =
    simple_allocator<Alloc> &&
    std::is_pointer_v<typename std::allocator_traits<frame_block_alloc_t<Alloc>>::pointer>;

inline void default_deallocate(void* frame, std::size_t frame_size) noexcept {
    const auto footer_offset = align_up(frame_size, alignof(deallocate_fn));
    ::operator delete(frame, footer_offset + sizeof(deallocate_fn));
}

template <class BlockAlloc>
void allocator_deallocate(void* frame, std::size_t frame_size) noexcept {
    const auto fn_offset = align_up(frame_size, alignof(deallocate_fn));
    const auto alloc_offset = align_up(fn_offset + sizeof(deallocate_fn), alignof(BlockAlloc));
    const auto total_bytes = alloc_offset + sizeof(BlockAlloc);
    const auto blocks_count = block_count_for(total_bytes);
    auto* bytes = static_cast<std::byte*>(frame);
    auto* stored = std::launder(reinterpret_cast<BlockAlloc*>(bytes + alloc_offset));
    BlockAlloc alloc = std::move(*stored);
    std::destroy_at(stored);
    std::allocator_traits<BlockAlloc>::deallocate(
        alloc, reinterpret_cast<aligned_frame_block*>(frame), blocks_count);
}

} // namespace detail

// C++26 [task.promise] p13-p19 (P3980R1): allocator_arg must appear first (or right
// after *this for member coroutines), decoupled from receiver environment get_allocator.
template <class DefaultAlloc = std::allocator<std::byte>> struct coroutine_frame_allocator {
    static void* operator new(std::size_t frame_size)
        requires std::default_initializable<DefaultAlloc>
    {
        if constexpr (std::same_as<DefaultAlloc, std::allocator<std::byte>>) {
            const auto fn_offset = detail::align_up(frame_size, alignof(detail::deallocate_fn));
            void* raw = ::operator new(fn_offset + sizeof(detail::deallocate_fn));
            auto* bytes = static_cast<std::byte*>(raw);
            std::construct_at(reinterpret_cast<detail::deallocate_fn*>(bytes + fn_offset),
                              &detail::default_deallocate);
            return raw;
        } else {
            return operator new(frame_size, std::allocator_arg, DefaultAlloc{});
        }
    }

    template <detail::raw_pointer_frame_allocator Alloc, class... Args>
    static void* operator new(std::size_t frame_size, std::allocator_arg_t, const Alloc& alloc,
                              Args&&...) {
        using block_alloc = detail::frame_block_alloc_t<Alloc>;
        block_alloc rebind{alloc};
        const auto fn_offset = detail::align_up(frame_size, alignof(detail::deallocate_fn));
        const auto alloc_offset =
            detail::align_up(fn_offset + sizeof(detail::deallocate_fn), alignof(block_alloc));
        const auto total_bytes = alloc_offset + sizeof(block_alloc);
        const auto blocks_count = detail::block_count_for(total_bytes);
        auto* blocks = std::allocator_traits<block_alloc>::allocate(rebind, blocks_count);
        auto* bytes = reinterpret_cast<std::byte*>(blocks);
        std::construct_at(reinterpret_cast<detail::deallocate_fn*>(bytes + fn_offset),
                          &detail::allocator_deallocate<block_alloc>);
        std::construct_at(reinterpret_cast<block_alloc*>(bytes + alloc_offset), std::move(rebind));
        return bytes;
    }

    template <class Self, detail::raw_pointer_frame_allocator Alloc, class... Args>
        requires(!std::same_as<std::remove_cvref_t<Self>, std::allocator_arg_t>)
    static void* operator new(std::size_t frame_size, Self&&, std::allocator_arg_t tag,
                              const Alloc& alloc, Args&&... args) {
        return operator new(frame_size, tag, alloc, std::forward<Args>(args)...);
    }

    static void operator delete(void* frame, std::size_t frame_size) noexcept {
        if (frame == nullptr) {
            return;
        }
        const auto fn_offset = detail::align_up(frame_size, alignof(detail::deallocate_fn));
        auto* bytes = static_cast<std::byte*>(frame);
        const auto fn = *std::launder(reinterpret_cast<detail::deallocate_fn*>(bytes + fn_offset));
        fn(frame, frame_size);
    }
};

template <class Promise> class coroutine_handle_owner {
    std::coroutine_handle<Promise> handle_{};

public:
    constexpr coroutine_handle_owner() noexcept = default;
    constexpr explicit coroutine_handle_owner(std::coroutine_handle<Promise> handle) noexcept
        : handle_(handle) {}

    coroutine_handle_owner(coroutine_handle_owner&& other) noexcept
        : handle_(std::exchange(other.handle_, {})) {}

    coroutine_handle_owner& operator=(coroutine_handle_owner&& other) noexcept {
        if (this != &other) {
            if (handle_) {
                handle_.destroy();
            }
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }

    ~coroutine_handle_owner() {
        if (handle_) {
            handle_.destroy();
        }
    }

    coroutine_handle_owner(const coroutine_handle_owner&) =
        delete ("a coroutine handle owner uniquely owns its frame");
    coroutine_handle_owner& operator=(const coroutine_handle_owner&) =
        delete ("a coroutine handle owner uniquely owns its frame");

    explicit operator bool() const noexcept { return handle_ != nullptr; }

    auto release() noexcept -> std::coroutine_handle<Promise> { return std::exchange(handle_, {}); }

    void resume_with(Promise::context_type* context, Promise::deliver_fn deliver) noexcept
        pre(handle_ != nullptr && deliver != nullptr) {
        handle_.promise().bind_completion(detail::resume_token{}, context, deliver, &handle_);
        handle_.resume();
    }
};

template <class Derived, class Outcome, class ErrorSignatures, class Context = void,
          class DefaultAlloc = std::allocator<std::byte>>
class sender_promise_base : public coroutine_frame_allocator<DefaultAlloc>,
                            public execution::with_awaitable_senders<Derived> {
public:
    using context_type = Context;
    using deliver_fn = void (*)(Context*, Outcome&&) noexcept;

protected:
    struct terminal_awaiter {
        sender_promise_base* promise;

        bool await_ready() const noexcept { return false; }

        void await_suspend(std::coroutine_handle<>) const noexcept {
            promise->complete_and_destroy();
        }

        void await_resume() const noexcept { std::unreachable(); }
    };

    Outcome outcome_{};
    Context* context_ = nullptr;
    deliver_fn deliver_ = nullptr;
    std::coroutine_handle<Derived>* owner_handle_ = nullptr;

    auto context() const noexcept -> const Context* { return context_; }

    void deliver_suspended() noexcept pre(deliver_ != nullptr) {
        auto outcome = std::move(outcome_);
        outcome_.template emplace<std::monostate>();
        auto* context = std::exchange(context_, nullptr);
        auto deliver = std::exchange(deliver_, nullptr);
        owner_handle_ = nullptr;
        deliver(context, std::move(outcome));
    }

public:
    void bind_completion(detail::resume_token, Context* context, deliver_fn deliver,
                         std::coroutine_handle<Derived>* owner_handle) noexcept
        pre(deliver_ == nullptr && deliver != nullptr && owner_handle != nullptr) {
        context_ = context;
        deliver_ = deliver;
        owner_handle_ = owner_handle;
    }

    auto initial_suspend() const noexcept -> std::suspend_always { return {}; }
    auto final_suspend() noexcept -> terminal_awaiter { return {this}; }

    auto get_env() const noexcept -> empty_env { return {}; }

    template <class Error>
        requires contains_error_v<ErrorSignatures, std::decay_t<Error>>
    auto yield_value(execution::with_error<Error> error) noexcept -> terminal_awaiter {
        unhandled_error(std::move(error.error));
        return {this};
    }

    template <class Error>
        requires contains_error_v<ErrorSignatures, std::decay_t<Error>>
    void unhandled_error(Error&& error) noexcept {
        using decayed = std::decay_t<Error>;
        outcome_.template emplace<error_box<decayed>>(std::forward<Error>(error));
    }

    void unhandled_stopped() noexcept { outcome_.template emplace<stopped_tag>(); }

    void unhandled_exception() noexcept {
        if constexpr (contains_error_v<ErrorSignatures, std::exception_ptr>) {
            outcome_.template emplace<error_box<std::exception_ptr>>(std::current_exception());
        } else {
            std::terminate();
        }
    }

    void complete_and_destroy() noexcept pre(deliver_ != nullptr && owner_handle_ != nullptr) {
        auto outcome = std::move(outcome_);
        auto* context = std::exchange(context_, nullptr);
        auto deliver = std::exchange(deliver_, nullptr);
        auto handle = std::coroutine_handle<Derived>::from_promise(*static_cast<Derived*>(this));
        *owner_handle_ = {};
        handle.destroy();
        deliver(context, std::move(outcome));
    }
};

} // namespace esp::execution::support
