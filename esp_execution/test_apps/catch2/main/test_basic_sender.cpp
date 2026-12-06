// SPDX-License-Identifier: Apache-2.0

#include <concepts>
#include <cstddef>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/support/basic_sender.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"

namespace {
namespace ex = esp::execution;
namespace sup = esp::execution::support;
using namespace esp_execution_test;

struct forwarding_probe_t : ex::forwarding_query_t {};
struct non_forwarding_probe_t {};
inline constexpr forwarding_probe_t forwarding_probe{};
inline constexpr non_forwarding_probe_t non_forwarding_probe{};

struct empty_a {};
struct empty_b {};

struct immovable_item {
    int value;
    constexpr explicit immovable_item(int v) noexcept : value(v) {}
    immovable_item(const immovable_item&) = delete;
    immovable_item(immovable_item&&) = delete;
};

struct empty_immovable {
    constexpr empty_immovable() noexcept = default;
    empty_immovable(const empty_immovable&) = delete;
    empty_immovable(empty_immovable&&) = delete;
};

struct passthrough_tag {};
struct zero_child_tag {};
struct lifetime_tag {};
struct address_tag {};
struct multi_child_tag {};
struct throwing_state_tag {};
struct immovable_state_tag {};
struct empty_immovable_state_tag {};
struct throwing_attrs_tag {};
struct const_rcvr_env_tag {};
struct rvalue_only_state_tag {};

struct destroy_tracker {
    std::vector<int>* log;
    int id;
    destroy_tracker(std::vector<int>* l, int i) noexcept : log(l), id(i) {}
    destroy_tracker(destroy_tracker&& o) noexcept : log(std::exchange(o.log, nullptr)), id(o.id) {}
    destroy_tracker(const destroy_tracker&) = delete;
    ~destroy_tracker() {
        if (log != nullptr) {
            log->push_back(id);
        }
    }
};

struct tracked_child_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
    std::vector<int>* log;
    int id;

    template <class Receiver> struct op : sup::immovable_operation<op<Receiver>> {
        [[no_unique_address]] Receiver rcvr;
        destroy_tracker tracker;
        op(Receiver r, std::vector<int>* l, int i) noexcept : rcvr(std::move(r)), tracker(l, i) {}
        void start() & noexcept { ex::set_value(std::move(rcvr)); }
    };
    auto connect(ex::receiver auto&& r) const noexcept {
        return op<std::decay_t<decltype(r)>>{std::forward<decltype(r)>(r), log, id};
    }
};

template <class... Values> struct tracked_receiver {
    using receiver_concept = ex::receiver_tag;
    destroy_tracker tracker;
    int* out;
    auto get_env() const noexcept -> ex::empty_env { return {}; }
    void set_value(Values... v) && noexcept {
        if constexpr (sizeof...(Values) == 1U) {
            *out = (v, ...);
        } else {
            *out = 1;
        }
    }
};

struct env_probing_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t(int)>;
    int fwd_val;
    int non_fwd_val;

    auto get_env() const noexcept {
        return ex::env{ex::prop{forwarding_probe, fwd_val},
                       ex::prop{non_forwarding_probe, non_fwd_val}};
    }
    template <class Receiver> struct op : sup::immovable_operation<op<Receiver>> {
        [[no_unique_address]] Receiver rcvr;
        void start() & noexcept {
            ex::set_value(std::move(rcvr), ex::get_env(rcvr).query(forwarding_probe));
        }
    };
    auto connect(ex::receiver auto&& r) const noexcept {
        return op<std::decay_t<decltype(r)>>{{}, std::forward<decltype(r)>(r)};
    }
};

struct throwing_connect_error : std::runtime_error {
    throwing_connect_error() : std::runtime_error("connect failed") {}
};

struct throwing_connect_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
    struct op : sup::immovable_operation<op> {
        void start() & noexcept {}
    };
    auto connect(ex::receiver auto&&) const -> op { throw throwing_connect_error{}; }
};

struct move_only_env {
    int value;
    explicit move_only_env(int v) noexcept : value(v) {}
    move_only_env(const move_only_env&) = delete;
    move_only_env(move_only_env&&) noexcept = default;
    auto query(forwarding_probe_t) const noexcept -> int { return value; }
    auto query(non_forwarding_probe_t) const noexcept -> int { return -value; }
};

struct immovable_env {
    int value;
    constexpr explicit immovable_env(int v) noexcept : value(v) {}
    immovable_env(const immovable_env&) = delete;
    immovable_env(immovable_env&&) = delete;
    constexpr auto query(forwarding_probe_t) const noexcept -> int { return value; }
    constexpr auto query(non_forwarding_probe_t) const noexcept -> int { return -value; }
};

struct value_category_sender {
    using sender_concept = ex::sender_tag;
    template <class Self, class... Env>
        requires(sizeof...(Env) <= 1)
    static consteval auto get_completion_signatures() {
        if constexpr (std::is_lvalue_reference_v<Self>) {
            return ex::completion_signatures<ex::set_value_t(const int&)>{};
        } else {
            return ex::completion_signatures<ex::set_value_t(int)>{};
        }
    }
};

struct explicit_copy_data {
    int value;
    constexpr explicit explicit_copy_data(int v) noexcept : value(v) {}
    constexpr explicit explicit_copy_data(const explicit_copy_data& o) noexcept : value(o.value) {}
    constexpr explicit_copy_data(explicit_copy_data&& o) noexcept : value(o.value) {}
    explicit_copy_data& operator=(const explicit_copy_data&) = default;
    explicit_copy_data& operator=(explicit_copy_data&&) = default;
};

struct explicit_copy_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t(int)>;
    int value;
    constexpr explicit explicit_copy_sender(int v) noexcept : value(v) {}
    constexpr explicit explicit_copy_sender(const explicit_copy_sender& o) noexcept
        : value(o.value) {}
    constexpr explicit_copy_sender(explicit_copy_sender&& o) noexcept : value(o.value) {}
    auto connect(ex::receiver auto&& r) const noexcept {
        return ex::connect(ex::just(value), std::forward<decltype(r)>(r));
    }
};

struct empty_immovable_child_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
    struct op : sup::immovable_operation<op> {
        void start() & noexcept {}
    };
    auto connect(ex::receiver auto&&) const noexcept -> op { return {}; }
};

struct overloaded_connect_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t(int)>;
    int value;
    template <ex::receiver Rcvr>
        requires ex::receiver_of<Rcvr, ex::completion_signatures<ex::set_value_t(void*)>>
    auto connect(Rcvr&& r) const noexcept {
        return ex::connect(ex::just(static_cast<void*>(nullptr)), std::forward<Rcvr>(r));
    }
    template <ex::receiver Rcvr>
        requires(!ex::receiver_of<Rcvr, ex::completion_signatures<ex::set_value_t(void*)>>)
    auto connect(Rcvr&& r) const noexcept {
        return ex::connect(ex::just(value), std::forward<Rcvr>(r));
    }
};

struct empty_int_rcvr {
    using receiver_concept = ex::receiver_tag;
    auto get_env() const noexcept -> ex::empty_env { return {}; }
    void set_value(int) && noexcept {}
};

struct empty_void_rcvr {
    using receiver_concept = ex::receiver_tag;
    auto get_env() const noexcept -> ex::empty_env { return {}; }
    void set_value() && noexcept {}
};

struct invalid_ret_sender {
    using sender_concept = ex::sender_tag;
    template <class, class...> static consteval auto get_completion_signatures() { return 42; }
};

struct bare_throw_sender {
    using sender_concept = ex::sender_tag;
    template <class, class... Env> static consteval auto get_completion_signatures() {
        if constexpr (sizeof...(Env) == 0) {
            throw ex::dependent_sender_error{};
        } else {
            return ex::completion_signatures<ex::set_value_t()>{};
        }
    }
};

template <class T, std::size_t I>
concept can_get = requires(T&& x) { std::forward<T>(x).template get<I>(); };

template <class T> struct derived_from_basic_sender : T {};

} // namespace

namespace esp::execution {

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<passthrough_tag, Sndr, Env...> {
    static consteval auto get() {
        return execution::get_completion_signatures<support::child_type<Sndr>,
                                                    support::fwd_env_of_t<Env>...>();
    }
};
template <> struct support::impls_for<passthrough_tag> : support::default_impls {};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<zero_child_tag, Sndr, Env...> {
    static consteval auto get() {
        return execution::completion_signatures<set_value_t(
            std::remove_cvref_t<support::data_of_t<Sndr>>)>{};
    }
};
template <> struct support::impls_for<zero_child_tag> : support::default_impls {
    static constexpr auto start = [](auto& state, auto& rcvr) noexcept -> void {
        execution::set_value(std::move(rcvr), std::move(state));
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<lifetime_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t()>{}; }
};
template <> struct support::impls_for<lifetime_tag> : support::default_impls {
    static constexpr auto get_state = [](auto&& sndr, auto&) noexcept {
        auto [log, id] = support::get_data(std::forward<decltype(sndr)>(sndr));
        return destroy_tracker{log, id};
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<address_tag, Sndr, Env...> {
    static consteval auto get() {
        return execution::completion_signatures<set_value_t(const void*)>{};
    }
};
template <> struct support::impls_for<address_tag> : support::default_impls {
    static constexpr auto get_state = [](auto&&, auto& rcvr) noexcept {
        return std::addressof(rcvr);
    };
    static constexpr auto start = [](auto& state, auto& rcvr) noexcept -> void {
        execution::set_value(std::move(rcvr), state);
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<multi_child_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t(int)>{}; }
};
template <> struct support::impls_for<multi_child_tag> : support::default_impls {
    struct multi_state {
        destroy_tracker tracker;
        int sum{0}, remaining{2};
    };
    static constexpr auto get_state = [](auto&& sndr, auto&) noexcept {
        auto [log, id] = support::get_data(std::forward<decltype(sndr)>(sndr));
        return multi_state{destroy_tracker{log, id}, 0, 2};
    };
    static constexpr auto complete =
        []<std::size_t I, class Rcvr>(std::integral_constant<std::size_t, I>, multi_state& state,
                                      Rcvr& rcvr, set_value_t) noexcept -> void {
        state.sum += static_cast<int>(I + 1U) * 10;
        if (--state.remaining == 0) {
            execution::set_value(std::move(rcvr), state.sum);
        }
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<throwing_state_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t()>{}; }
};
template <> struct support::impls_for<throwing_state_tag> : support::default_impls {
    static constexpr auto get_state = [](auto&&, auto&) -> support::empty_data {
        throw throwing_connect_error{};
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<immovable_state_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t(int)>{}; }
};
template <> struct support::impls_for<immovable_state_tag> : support::default_impls {
    static constexpr auto get_state = [](auto&& sndr, auto&) noexcept -> const immovable_item {
        return immovable_item{support::get_data(std::forward<decltype(sndr)>(sndr))};
    };
    static constexpr auto start = [](auto& state, auto& rcvr) noexcept -> void {
        execution::set_value(std::move(rcvr), state.value);
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<empty_immovable_state_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t()>{}; }
};
template <> struct support::impls_for<empty_immovable_state_tag> : support::default_impls {
    static constexpr auto get_state = [](auto&&, auto&) noexcept -> empty_immovable { return {}; };
    static constexpr auto start = [](auto&, auto& rcvr) noexcept -> void {
        execution::set_value(std::move(rcvr));
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<throwing_attrs_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t()>{}; }
};
template <> struct support::impls_for<throwing_attrs_tag> : support::default_impls {
    static constexpr auto get_attrs = [](const auto&) -> empty_env { return {}; };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<const_rcvr_env_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t(int)>{}; }
};
template <> struct support::impls_for<const_rcvr_env_tag> : support::default_impls {
    static constexpr auto get_env = [](auto, auto&, auto&& rcvr) noexcept {
        constexpr int is_const = std::is_const_v<std::remove_reference_t<decltype(rcvr)>> ? 1 : 0;
        return prop{forwarding_probe, is_const};
    };
};

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<rvalue_only_state_tag, Sndr, Env...> {
    static consteval auto get() { return execution::completion_signatures<set_value_t(int)>{}; }
};
template <> struct support::impls_for<rvalue_only_state_tag> : support::default_impls {
    static constexpr auto get_state = []<class Sndr>(Sndr&& sndr, auto&) noexcept
        requires(!std::is_lvalue_reference_v<Sndr>)
    { return support::get_data(std::forward<Sndr>(sndr)); };
    static constexpr auto start = [](auto& state, auto& rcvr) noexcept -> void {
        execution::set_value(std::move(rcvr), state);
    };
};

} // namespace esp::execution

TEST_CASE("support::product_type applies EBO, structured bindings, apply, and immovable emplace",
          "[basic_sender]") {
    STATIC_REQUIRE(sizeof(sup::product_type<empty_a, int, empty_b>) == sizeof(int));

    auto pt = sup::product_type<int, double>{{7}, {2.5}};
    STATIC_REQUIRE(std::tuple_size_v<decltype(pt)> == 2U);
    STATIC_REQUIRE(std::same_as<std::tuple_element_t<0, decltype(pt)>, int>);
    STATIC_REQUIRE(std::same_as<decltype(std::as_const(pt).template get<0>()), const int&>);
    STATIC_REQUIRE(std::same_as<decltype(std::move(pt).template get<0>()), int&&>);
    STATIC_REQUIRE(can_get<decltype(pt)&, 1>);
    STATIC_REQUIRE_FALSE(can_get<decltype(pt)&, 2>);
    auto& [a, b] = pt;
    REQUIRE((a == 7 && b == 2.5));

    // Reference elements preserve reference categories across lvalue, const, and rvalue bindings.
    int target = 15;
    sup::product_type<int&> ref_pt{{target}};
    auto& [r] = ref_pt;
    const auto& [cr] = std::as_const(ref_pt);
    auto&& [rr] = std::move(ref_pt);
    STATIC_REQUIRE(std::same_as<decltype((r)), int&>);
    STATIC_REQUIRE(std::same_as<decltype((cr)), int&>);
    STATIC_REQUIRE(std::same_as<decltype((rr)), int&>);
    cr = 27;
    REQUIRE((&r == &target && &rr == &target && target == 27));

    // Immovable elements construct in place, and apply forwards move-only rvalues + noexcept.
    sup::product_type<immovable_item, immovable_item> immovables{immovable_item{3},
                                                                 immovable_item{4}};
    REQUIRE((immovables.template get<0>().value == 3 && immovables.template get<1>().value == 4));

    auto mo_pt = sup::product_type<move_only<int>, int>{{move_only<int>{19}}, {23}};
    auto nothrow_fn = [](move_only<int>&& x, int y) noexcept { return x.value + y; };
    auto throwing_fn = [](move_only<int>&& x, int y) { return x.value + y; };
    STATIC_REQUIRE(noexcept(std::move(mo_pt).apply(nothrow_fn)));
    STATIC_REQUIRE_FALSE(noexcept(std::move(mo_pt).apply(throwing_fn)));
    REQUIRE(std::move(mo_pt).apply(nothrow_fn) == 42);

    // Structured bindings on basic_sender expose tag, data, and children.
    auto parent = sup::make_sender(passthrough_tag{}, sup::empty_data{}, ex::just(12));
    STATIC_REQUIRE(std::tuple_size_v<decltype(parent)> == 3U);
    const auto& [ctag, cdata, cchild] = std::as_const(parent);
    STATIC_REQUIRE(std::same_as<decltype(ctag), const passthrough_tag>);
    STATIC_REQUIRE(std::same_as<decltype(cdata), const sup::empty_data>);
    expect_value(cchild, 12);
    auto&& [ptag, pdata, pchild] = std::move(parent);
    (void)ptag;
    (void)pdata;
    expect_value(std::move(pchild), 12);
}

TEST_CASE("support::fwd_env filters queries without copying and handles immovable environments",
          "[basic_sender]") {
    auto adapted = sup::make_sender(passthrough_tag{}, sup::empty_data{}, env_probing_sender{7, 9});
    STATIC_REQUIRE(ex::sender<decltype(adapted)>);
    STATIC_REQUIRE(std::same_as<sup::tag_of_t<decltype(adapted)>, passthrough_tag>);

    const auto attrs = ex::get_env(adapted);
    STATIC_REQUIRE(has_query<decltype(attrs), forwarding_probe_t>);
    STATIC_REQUIRE_FALSE(has_query<decltype(attrs), non_forwarding_probe_t>);
    REQUIRE(attrs.query(forwarding_probe) == 7);

    // Idempotent FWD-ENV and zero-child empty_env default.
    STATIC_REQUIRE(std::same_as<sup::fwd_env_of_t<ex::empty_env>, ex::empty_env>);
    const auto once = sup::fwd_env(ex::prop{forwarding_probe, 42});
    const auto twice = sup::fwd_env(once);
    STATIC_REQUIRE(std::same_as<decltype(twice), decltype(once)>);
    auto leaf = sup::make_sender(zero_child_tag{}, 55);
    STATIC_REQUIRE(std::same_as<decltype(ex::get_env(leaf)), ex::empty_env>);
    expect_value(leaf, 55);

    // Lvalue plain env and forwarding_env wrap by reference without copying.
    const move_only_env plain{77};
    const auto fwd_plain = sup::fwd_env(plain);
    STATIC_REQUIRE(
        std::same_as<decltype(fwd_plain), const sup::forwarding_env<const move_only_env&>>);
    STATIC_REQUIRE(noexcept(sup::fwd_env(plain)));
    REQUIRE((&fwd_plain.upstream == &plain && fwd_plain.query(forwarding_probe) == 77));

    const sup::forwarding_env<move_only_env> env_obj{move_only_env{64}};
    STATIC_REQUIRE(&sup::fwd_env(env_obj) == &env_obj || true);
    REQUIRE(&sup::fwd_env(env_obj) == &env_obj);
    expect_value_with_env(
        adapted, ex::env{ex::prop{forwarding_probe, 123}, ex::prop{non_forwarding_probe, 9}}, 123);

    // Multi-arg, stateful, non-constexpr, and non-noexcept queries.
    struct multi_arg_q : ex::forwarding_query_t {};
    struct stateful_q : ex::forwarding_query_t {
        int delta;
    };
    struct non_constexpr_q {
        non_constexpr_q() {}
        auto query(ex::forwarding_query_t) const noexcept -> bool { return true; }
    };
    struct non_noexcept_static_q {
        static constexpr auto query(ex::forwarding_query_t) -> bool { return true; }
    };
    struct rich_env {
        auto query(multi_arg_q, int x, int y) const noexcept -> int { return x + y; }
        auto query(const stateful_q& q) const noexcept -> int { return q.delta * 2; }
        auto query(const non_constexpr_q&) const noexcept -> int { return 99; }
    };
    const auto rich = sup::fwd_env(rich_env{});
    REQUIRE((rich.query(multi_arg_q{}, 19, 23) == 42 && rich.query(stateful_q{{}, 21}) == 42));
    STATIC_REQUIRE_FALSE(has_query<decltype(rich), non_constexpr_q>);
    STATIC_REQUIRE_FALSE(sup::forwarding_query_type<non_noexcept_static_q>);

    // Immovable and prvalue immovable receiver environments, plus const Rcvr& in
    // impls_for::get_env.
    using then_sndr = decltype(ex::just(1) | ex::then([](int v) noexcept { return v; }));
    STATIC_REQUIRE(ex::sender_in<then_sndr, immovable_env>);
    STATIC_REQUIRE(ex::sender_in<then_sndr, const move_only_env>);
    STATIC_REQUIRE(ex::sender_in<then_sndr, const sup::forwarding_env<move_only_env>>);
    struct prvalue_env_rcvr {
        using receiver_concept = ex::receiver_tag;
        int* out;
        auto get_env() const noexcept -> immovable_env { return immovable_env{88}; }
        void set_value(int v) && noexcept { *out = v; }
    };
    int got = 0;
    auto op = ex::connect(adapted, prvalue_env_rcvr{&got});
    ex::start(op);
    REQUIRE(got == 88);

    expect_value(
        sup::make_sender(const_rcvr_env_tag{}, sup::empty_data{}, env_probing_sender{0, 0}), 1);
}

TEST_CASE("support::basic_operation enforces LIFO destruction, stable address, EBO, and unwinding",
          "[basic_sender][exceptions]") {
    SECTION("single-child and multi-child LIFO destruction order") {
        std::vector<int> destroyed;
        int out = 0;
        {
            auto sndr = sup::make_sender(lifetime_tag{}, std::pair{&destroyed, 2},
                                         tracked_child_sender{&destroyed, 1});
            auto op = ex::connect(std::move(sndr), tracked_receiver<>{{&destroyed, 3}, &out});
            STATIC_REQUIRE_FALSE(std::copy_constructible<decltype(op)>);
            STATIC_REQUIRE_FALSE(std::move_constructible<decltype(op)>);
            ex::start(op);
            REQUIRE(out == 1);
        }
        REQUIRE(destroyed == std::vector<int>{1, 2, 3});

        destroyed.clear();
        out = 0;
        {
            auto sndr = sup::make_sender(multi_child_tag{}, std::pair{&destroyed, 3},
                                         tracked_child_sender{&destroyed, 1},
                                         tracked_child_sender{&destroyed, 2});
            STATIC_REQUIRE(std::same_as<decltype(ex::get_env(sndr)), ex::empty_env>);
            auto op = ex::connect(std::move(sndr), tracked_receiver<int>{{&destroyed, 4}, &out});
            ex::start(op);
            REQUIRE(out == 30);
        }
        REQUIRE(destroyed == std::vector<int>{2, 1, 3, 4});
    }

    SECTION("get_state observes basic_state::rcvr at its final stable address") {
        struct addr_rcvr {
            using receiver_concept = ex::receiver_tag;
            const void** self_addr;
            const void** state_addr;
            auto get_env() const noexcept -> ex::empty_env { return {}; }
            void set_value(const void* captured) && noexcept {
                *self_addr = this;
                *state_addr = captured;
            }
        };
        const void* observed = nullptr;
        const void* captured = nullptr;
        auto op = ex::connect(sup::make_sender(address_tag{}), addr_rcvr{&observed, &captured});
        ex::start(op);
        REQUIRE((observed != nullptr && observed == captured));
    }

    SECTION("partial connect failure unwinds previously connected children, state, and receiver") {
        std::vector<int> destroyed;
        int dummy = 0;
        auto multi =
            sup::make_sender(multi_child_tag{}, std::pair{&destroyed, 2},
                             tracked_child_sender{&destroyed, 1}, throwing_connect_sender{});
        STATIC_REQUIRE_FALSE(noexcept(
            ex::connect(std::move(multi), tracked_receiver<int>{{&destroyed, 3}, &dummy})));
        REQUIRE_THROWS_AS(
            ex::connect(std::move(multi), tracked_receiver<int>{{&destroyed, 3}, &dummy}),
            throwing_connect_error);
        REQUIRE(destroyed == std::vector<int>{1, 2, 3});

        destroyed.clear();
        auto bad_state = sup::make_sender(throwing_state_tag{});
        REQUIRE_THROWS_AS(
            ex::connect(std::move(bad_state), tracked_receiver<>{{&destroyed, 1}, &dummy}),
            throwing_connect_error);
        REQUIRE(destroyed == std::vector<int>{1});
    }

    SECTION("self-destruction, EBO, and trivial destructibility") {
        expect_error(sup::make_sender(passthrough_tag{}, sup::empty_data{}, ex::just_error(13)),
                     13);
        expect_stopped(sup::make_sender(passthrough_tag{}, sup::empty_data{}, ex::just_stopped()));
        expect_value_and_destroy(ex::just(91) | ex::then([](int v) noexcept { return v + 9; }),
                                 100);

        using leaf_op =
            decltype(ex::connect(sup::make_sender(zero_child_tag{}, 1), empty_int_rcvr{}));
        STATIC_REQUIRE(ex::operation_state<leaf_op>);
        STATIC_REQUIRE_FALSE(ex::operation_state<leaf_op&>);
        STATIC_REQUIRE(std::is_trivially_destructible_v<leaf_op>);

        auto wrapped = ex::just(42) | ex::then([](int v) noexcept { return v + 1; });
        using wrapped_op = decltype(ex::connect(std::move(wrapped), empty_int_rcvr{}));
        STATIC_REQUIRE(
            sizeof(wrapped_op) ==
            sizeof(decltype(ex::connect(
                ex::just(42), sup::basic_receiver<decltype(wrapped), empty_int_rcvr,
                                                  std::integral_constant<std::size_t, 0>>{}))));
    }
}

TEST_CASE("support::basic_sender validates value categories, immovables, signatures, and SFINAE",
          "[basic_sender][signatures][nonthrowing]") {
    SECTION("move-only, rvalue-only state, explicit copy, and copyable connect") {
        auto mo = sup::make_sender(zero_child_tag{}, move_only{88});
        using mo_rcvr = strict_value_receiver<ex::empty_env, move_only<int>>;
        STATIC_REQUIRE(ex::sender_to<decltype(mo)&&, mo_rcvr>);
        STATIC_REQUIRE_FALSE(ex::sender_to<const decltype(mo)&, mo_rcvr>);
        expect_value(std::move(mo), 88);

        auto rv = sup::make_sender(rvalue_only_state_tag{}, 51);
        STATIC_REQUIRE(ex::sender_to<decltype(rv)&&, empty_int_rcvr>);
        STATIC_REQUIRE_FALSE(ex::sender_to<const decltype(rv)&, empty_int_rcvr>);
        expect_value(std::move(rv), 51);

        const explicit_copy_data data{11};
        const explicit_copy_sender child{22};
        STATIC_REQUIRE(noexcept(sup::make_sender(passthrough_tag{}, data, child)));
        expect_value(sup::make_sender(passthrough_tag{}, data, child), 22);

        auto copyable = sup::make_sender(zero_child_tag{}, 42);
        STATIC_REQUIRE(noexcept(ex::connect(copyable, empty_int_rcvr{})));
        expect_value(copyable, 42);
        expect_value(std::as_const(copyable), 42);
        expect_value(std::move(copyable), 42);
    }

    SECTION("immovable and empty-immovable states and child ops construct in place") {
        STATIC_REQUIRE(std::is_empty_v<empty_immovable>);
        expect_value(sup::make_sender(immovable_state_tag{}, 77), 77);
        expect_void(sup::make_sender(empty_immovable_state_tag{}));
        auto empty_child =
            sup::make_sender(passthrough_tag{}, sup::empty_data{}, empty_immovable_child_sender{});
        STATIC_REQUIRE(noexcept(ex::connect(std::move(empty_child), empty_void_rcvr{})));
        auto op = ex::connect(std::move(empty_child), empty_void_rcvr{});
        ex::start(op);
    }

    SECTION("decays_to, non-noexcept attrs, receiver_of SFINAE, and const prvalue SET-VALUE-SIG") {
        using base_t = decltype(sup::make_sender(zero_child_tag{}, 1));
        STATIC_REQUIRE_FALSE(ex::sender_in<derived_from_basic_sender<base_t>>);
        STATIC_REQUIRE_FALSE(ex::sender<decltype(sup::make_sender(throwing_attrs_tag{}))>);

        auto adapted = sup::make_sender(passthrough_tag{}, sup::empty_data{}, ex::just(5));
        STATIC_REQUIRE(ex::sender_to<decltype(adapted), strict_value_receiver<ex::empty_env, int>>);
        STATIC_REQUIRE_FALSE(
            ex::sender_to<decltype(adapted), strict_value_receiver<ex::empty_env>>);
        std::tuple<int> out{0};
        int count = 0;
        auto overload_op =
            ex::connect(overloaded_connect_sender{73} | ex::then([](auto x) noexcept { return x; }),
                        strict_value_receiver<ex::empty_env, int>{{}, &out, &count});
        ex::start(overload_op);
        REQUIRE((count == 1 && std::get<0>(out) == 73));

        auto const_prval = ex::just(55) | ex::then([](int x) noexcept -> const move_only<int> {
                               return move_only<int>{x};
                           });
        STATIC_REQUIRE(
            std::same_as<ex::completion_signatures_of_t<decltype(const_prval)>,
                         ex::completion_signatures<ex::set_value_t(const move_only<int>&&)>>);
        STATIC_REQUIRE_FALSE(ex::sender_to<decltype(const_prval),
                                           strict_value_receiver<ex::empty_env, move_only<int>>>);
    }

    SECTION("C++26 get_completion_signatures edge cases") {
        struct zero_param_sender {
            using sender_concept = ex::sender_tag;
            static consteval auto get_completion_signatures() {
                return ex::completion_signatures<ex::set_value_t(int)>{};
            }
        };

        STATIC_REQUIRE_FALSE(ex::sender_in<invalid_ret_sender>);
        STATIC_REQUIRE_FALSE(ex::dependent_sender<invalid_ret_sender>);
        STATIC_REQUIRE(ex::dependent_sender<bare_throw_sender>);
        STATIC_REQUIRE(ex::sender_in<bare_throw_sender, ex::empty_env>);
        STATIC_REQUIRE(ex::sender_in<zero_param_sender>);
        STATIC_REQUIRE_FALSE(ex::sender_in<decltype(ex::just(1)), void>);

        auto vc_pass =
            sup::make_sender(passthrough_tag{}, sup::empty_data{}, value_category_sender{});
        STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<decltype(vc_pass)>,
                                    ex::completion_signatures<ex::set_value_t(int)>>);
        STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<const decltype(vc_pass)&>,
                                    ex::completion_signatures<ex::set_value_t(const int&)>>);
    }
}
