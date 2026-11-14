// SPDX-License-Identifier: Apache-2.0
#include "test_support.hpp"
#include "esp_platform_cpp/error.hpp"
#include <string>
#include <string_view>

namespace {
using namespace esp_platform_test;
struct fake_driver {
    int fail_stage = 0;
    esp_err_t error = ESP_ERR_NO_MEM;
    esp_err_t device_cleanup_error = ESP_OK;
    esp_err_t bus_cleanup_error = ESP_OK;
    bool bus_owned = false;
    bool device_owned = false;
    bool valid_handles = true;
    std::string cleanup;
    int bus_storage{}, device_storage{};

    auto bus_handle() noexcept -> i2c_master_bus_handle_t {
        return reinterpret_cast<i2c_master_bus_handle_t>(&bus_storage);
    }
    auto device_handle() noexcept -> i2c_master_dev_handle_t {
        return reinterpret_cast<i2c_master_dev_handle_t>(&device_storage);
    }
};
fake_driver* active = nullptr;
struct fixture : fake_driver {
    fixture() { active = this; }
    ~fixture() { active = nullptr; }
};
} // namespace

extern "C" {
esp_err_t __real_i2c_new_master_bus(const i2c_master_bus_config_t*, i2c_master_bus_handle_t*);
esp_err_t __real_i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t*,
                                           i2c_master_dev_handle_t*);
esp_err_t __real_i2c_master_bus_rm_device(i2c_master_dev_handle_t);
esp_err_t __real_i2c_del_master_bus(i2c_master_bus_handle_t);
esp_err_t __wrap_i2c_new_master_bus(const i2c_master_bus_config_t* config,
                                    i2c_master_bus_handle_t* output) {
    if (!active)
        return __real_i2c_new_master_bus(config, output);
    if (active->bus_owned)
        return ESP_ERR_INVALID_STATE;
    if (active->fail_stage == 1)
        return active->error;
    active->bus_owned = true;
    *output = active->bus_handle();
    return ESP_OK;
}
esp_err_t __wrap_i2c_master_bus_add_device(i2c_master_bus_handle_t bus,
                                           const i2c_device_config_t* config,
                                           i2c_master_dev_handle_t* output) {
    if (!active)
        return __real_i2c_master_bus_add_device(bus, config, output);
    if (bus != active->bus_handle() || !active->bus_owned) {
        active->valid_handles = false;
        return ESP_ERR_INVALID_ARG;
    }
    if (active->fail_stage == 2)
        return active->error;
    active->device_owned = true;
    *output = active->device_handle();
    return ESP_OK;
}
esp_err_t __wrap_i2c_master_bus_rm_device(i2c_master_dev_handle_t device) {
    if (!active)
        return __real_i2c_master_bus_rm_device(device);
    active->cleanup += 'd';
    if (device != active->device_handle() || !active->device_owned) {
        active->valid_handles = false;
        return ESP_ERR_INVALID_ARG;
    }
    if (active->device_cleanup_error != ESP_OK)
        return active->device_cleanup_error;
    active->device_owned = false;
    return ESP_OK;
}
esp_err_t __wrap_i2c_del_master_bus(i2c_master_bus_handle_t bus) {
    if (!active)
        return __real_i2c_del_master_bus(bus);
    active->cleanup += 'b';
    if (bus != active->bus_handle() || !active->bus_owned) {
        active->valid_handles = false;
        return ESP_ERR_INVALID_ARG;
    }
    if (active->device_owned)
        return ESP_ERR_INVALID_STATE;
    if (active->bus_cleanup_error != ESP_OK)
        return active->bus_cleanup_error;
    active->bus_owned = false;
    return ESP_OK;
}
} // extern "C"
using namespace esp_platform_test;

TEST_CASE("I2C HAL acquisition errors preserve exception details and reverse cleanup",
          "[i2c][.][faults][hal]") {
    fixture driver;
    driver.fail_stage = 1;
    const char* expected_operation = "i2c_new_master_bus";
    const char* expected_cleanup = "";

    SECTION("bus allocation fails") { driver.error = ESP_ERR_NO_MEM; }
    SECTION("the requested bus controller is already in use") {
        driver.error = ESP_ERR_INVALID_STATE;
    }
    SECTION("device allocation fails after acquiring the bus") {
        driver.fail_stage = 2;
        driver.error = ESP_ERR_NO_MEM;
        expected_operation = "i2c_master_bus_add_device";
        expected_cleanup = "b";
    }

    bool caught = false;
    try {
        hal::master_bus bus{bus_configuration(false)};
        hal::device device{bus, device_configuration()};
    } catch (const std::system_error& exception) {
        caught = true;
        CHECK(exception.code().value() == driver.error);
        CHECK(&exception.code().category() == &esp::platform::idf_category());
        CHECK(exception.code().message() == esp_err_to_name(driver.error));
        CHECK(std::string_view{exception.what()}.find(expected_operation) !=
              std::string_view::npos);
    }
    CHECK(caught);
    CHECK(driver.cleanup == expected_cleanup);
    CHECK(driver.valid_handles);
    CHECK_FALSE(driver.bus_owned);
    CHECK_FALSE(driver.device_owned);
}

TEST_CASE("I2C cleanup errors do not interrupt destruction", "[i2c][.][faults][hal]") {
    fixture driver;
    SECTION("device removal fails and prevents bus deletion") {
        driver.device_cleanup_error = ESP_ERR_INVALID_STATE;
    }
    SECTION("bus deletion fails after the device is removed") {
        driver.bus_cleanup_error = ESP_FAIL;
    }

    {
        hal::master_bus bus{bus_configuration(false)};
        hal::device device{bus, device_configuration()};
    }

    CHECK(driver.cleanup == "db");
    CHECK(driver.valid_handles);
    CHECK(driver.device_owned == (driver.device_cleanup_error != ESP_OK));
    CHECK(driver.bus_owned);
}

TEST_CASE("I2C cleanup errors preserve an acquisition exception during unwinding",
          "[i2c][.][faults][hal]") {
    fixture driver;
    driver.fail_stage = 2;
    driver.error = ESP_ERR_NO_MEM;
    driver.bus_cleanup_error = ESP_FAIL;
    bool caught = false;
    try {
        hal::master_bus bus{bus_configuration(false)};
        hal::device device{bus, device_configuration()};
    } catch (const std::system_error& exception) {
        caught = true;
        CHECK(exception.code().value() == ESP_ERR_NO_MEM);
    }
    CHECK(caught);
    CHECK(driver.cleanup == "b");
    CHECK(driver.valid_handles);
    CHECK(driver.bus_owned);
    CHECK_FALSE(driver.device_owned);
}
