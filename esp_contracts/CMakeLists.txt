idf_build_get_property(contracts_target IDF_TARGET)

set(contracts_priv_requires log)
if(NOT contracts_target STREQUAL "linux")
    list(APPEND contracts_priv_requires esp_rom esp_system freertos)
endif()

idf_component_register(
    SRCS "esp_contracts.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES ${contracts_priv_requires}
)

set(contracts_semantic "enforce")
if(CONFIG_ESP_CONTRACTS_DEFAULT_SEMANTIC_QUICK_ENFORCE)
    set(contracts_semantic "quick_enforce")
elseif(CONFIG_ESP_CONTRACTS_DEFAULT_SEMANTIC_OBSERVE)
    set(contracts_semantic "observe")
elseif(CONFIG_ESP_CONTRACTS_DEFAULT_SEMANTIC_IGNORE)
    set(contracts_semantic "ignore")
endif()

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_26)
target_compile_options(
    ${COMPONENT_LIB}
    PUBLIC
        $<$<COMPILE_LANGUAGE:CXX>:-fcontracts>
        $<$<COMPILE_LANGUAGE:CXX>:-freflection>
)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(
        ${COMPONENT_LIB}
        PUBLIC
            $<$<COMPILE_LANGUAGE:CXX>:-fcontract-evaluation-semantic=${contracts_semantic}>
    )
endif()
