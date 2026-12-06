// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/concepts.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/meta.hpp"

namespace esp::execution {
namespace detail {

struct empty_variant {
    empty_variant() = delete;
};

template <class Types> struct as_variant;
template <> struct as_variant<support::type_list<>> {
    using type = empty_variant;
};
template <class... Types> struct as_variant<support::type_list<Types...>> {
    using type = std::variant<Types...>;
};

template <class... Types>
using variant_or_empty = as_variant<support::unique_types_t<std::decay_t<Types>...>>::type;

template <class SelectedTag, class Signature, template <class...> class Tuple>
struct gather_signature;

template <class SelectedTag, class Tag, class... Arguments, template <class...> class Tuple>
    requires(!std::same_as<SelectedTag, Tag>)
struct gather_signature<SelectedTag, Tag(Arguments...), Tuple> {
    using type = support::type_list<>;
};

template <class Tag, class... Arguments, template <class...> class Tuple>
    requires support::valid_template_application<Tuple, Arguments...>
struct gather_signature<Tag, Tag(Arguments...), Tuple> {
    using type = support::type_list<support::meta_apply_t<Tuple, Arguments...>>;
};

template <template <class...> class Variant, class... Types>
auto apply_type_list(support::type_list<Types...>)
    -> std::type_identity<support::meta_apply_t<Variant, Types...>>;

template <class Tag, template <class...> class Tuple, template <class...> class Variant,
          class... Signatures>
auto gather_signatures(completion_signatures<Signatures...>) -> decltype(apply_type_list<Variant>(
    support::type_list_cat_t<typename gather_signature<Tag, Signatures, Tuple>::type...>{}));

template <class... Values> using default_set_value = completion_signatures<set_value_t(Values...)>;

template <class Error> using default_set_error = completion_signatures<set_error_t(Error)>;

template <class Errors, template <class> class SetError> struct map_error_list;

template <class... Errors, template <class> class SetError>
    requires((requires { typename SetError<Errors>; }) && ...)
struct map_error_list<support::type_list<Errors...>, SetError> {
    using type = support::type_list<SetError<Errors>...>;
};

template <class SignatureLists> struct concat_signature_lists;

template <class... Lists>
    requires(support::is_completion_signatures<Lists> && ...)
struct concat_signature_lists<support::type_list<Lists...>> {
    using type = support::completion_signatures_cat_t<Lists...>;
};

template <class InputSignatures, class AdditionalSignatures, template <class...> class SetValue,
          template <class> class SetError, class SetStopped>
    requires support::is_completion_signatures<InputSignatures> &&
             support::is_completion_signatures<AdditionalSignatures> &&
             support::is_completion_signatures<SetStopped>
struct transform_signatures {
    using value_lists = decltype(gather_signatures<set_value_t, SetValue, support::type_list>(
        std::declval<InputSignatures>()))::type;
    using raw_errors =
        decltype(gather_signatures<set_error_t, std::type_identity_t, support::type_list>(
            std::declval<InputSignatures>()))::type;
    using error_lists = map_error_list<raw_errors, SetError>::type;
    static constexpr bool has_stopped = !std::same_as<
        support::type_list<>,
        typename decltype(gather_signatures<set_stopped_t, support::type_list, support::type_list>(
            std::declval<InputSignatures>()))::type>;
    using stopped_list =
        std::conditional_t<has_stopped, support::type_list<SetStopped>, support::type_list<>>;
    using all_lists = support::type_list_cat_t<support::type_list<AdditionalSignatures>,
                                               value_lists, error_lists, stopped_list>;
    using type = concat_signature_lists<all_lists>::type;
};

} // namespace detail

// P2300R10 [exec.utils.cmplsigs]: collect the selected argument packs without
// applying the Tuple template to error or stopped completions. Custom Variant
// templates control their own handling of duplicates and empty collections.
template <class Sender, class Env = empty_env,
          template <class...> class Tuple = support::decayed_tuple,
          template <class...> class Variant = detail::variant_or_empty>
    requires sender_in<Sender, Env>
using value_types_of_t = decltype(detail::gather_signatures<set_value_t, Tuple, Variant>(
    std::declval<completion_signatures_of_t<Sender, Env>>()))::type;

template <class Sender, class Env = empty_env,
          template <class...> class Variant = detail::variant_or_empty>
    requires sender_in<Sender, Env>
using error_types_of_t =
    decltype(detail::gather_signatures<set_error_t, std::type_identity_t, Variant>(
        std::declval<completion_signatures_of_t<Sender, Env>>()))::type;

template <class Sender, class Env = empty_env>
    requires sender_in<Sender, Env>
inline constexpr bool sends_stopped =
    !std::same_as<support::type_list<>,
                  typename decltype(detail::gather_signatures<set_stopped_t, support::type_list,
                                                              support::type_list>(
                      std::declval<completion_signatures_of_t<Sender, Env>>()))::type>;

// P2300R10 [exec.utils.tfxcmplsigs]: transform and merge completion signatures.
template <class InputSignatures, class AdditionalSignatures = completion_signatures<>,
          template <class...> class SetValue = detail::default_set_value,
          template <class> class SetError = detail::default_set_error,
          class SetStopped = completion_signatures<set_stopped_t()>>
    requires support::is_completion_signatures<InputSignatures> &&
                 support::is_completion_signatures<AdditionalSignatures> &&
                 support::is_completion_signatures<SetStopped>
using transform_completion_signatures =
    detail::transform_signatures<InputSignatures, AdditionalSignatures, SetValue, SetError,
                                 SetStopped>::type;

template <class Sender, class Env = empty_env, class AdditionalSignatures = completion_signatures<>,
          template <class...> class SetValue = detail::default_set_value,
          template <class> class SetError = detail::default_set_error,
          class SetStopped = completion_signatures<set_stopped_t()>>
    requires sender_in<Sender, Env>
using transform_completion_signatures_of =
    transform_completion_signatures<completion_signatures_of_t<Sender, Env>, AdditionalSignatures,
                                    SetValue, SetError, SetStopped>;

} // namespace esp::execution
