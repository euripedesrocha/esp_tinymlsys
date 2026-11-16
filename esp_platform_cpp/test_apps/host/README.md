# Linux platform unit tests

This Catch2 app runs `esp_platform_cpp` wrapper unit tests on Linux, including
the resource tests. It uses the real wrapper sources with mocked ESP-IDF
driver calls. For emulator and hardware integration tests, see the [native
test README](../catch2/README.md).

Use the workspace ESP-IDF environment and `g++-16`, which supports the C++26
reflection and contracts features required by the component. From the
repository root, run:

```sh
pytest esp_platform_cpp/test_apps/catch2/pytest_platform_console.py --run-on host -v
```

The runner builds the Linux app and executes the tests. A successful run ends
with pytest reporting `passed`.
