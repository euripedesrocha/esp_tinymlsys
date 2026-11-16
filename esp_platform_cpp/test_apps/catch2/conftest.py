# SPDX-License-Identifier: Apache-2.0
import logging
import os
import shutil
import sys
import subprocess
from pathlib import Path

import pytest


collect_ignore = ["managed_components"]


def pytest_addoption(parser):
    group = parser.getgroup("esp-idf apps")
    if not getattr(parser, "_esp_idf_options_registered", False):
        group.addoption(
            "--run-on", choices=("emulator", "host", "target"), default="emulator",
            help="Execution mode: host unit tests, emulator integration, or attached target",
        )
        parser._esp_idf_options_registered = True
    group.addoption(
        "--suite", choices=("unit", "core", "hardware"), default=None,
        help="Test profile; defaults to unit on host, core on emulator, hardware on target",
    )


def selected_suites(config):
    mode = config.getoption("run_on")
    suite = config.getoption("suite")
    expected = {"host": "unit", "emulator": "core", "target": "hardware"}[mode]
    if suite and suite != expected:
        raise pytest.UsageError(f"--run-on {mode} requires --suite {expected}")
    suites = [expected]
    if mode == "host" and config.getoption("target") not in (None, "linux"):
        raise pytest.UsageError("Host tests require --target linux")
    if mode == "emulator" and "core" in suites and config.getoption("target") not in (None, "esp32s3"):
        raise pytest.UsageError("The simulated register device currently requires esp32s3; other chips support build-only validation")
    if mode == "target" and config.getoption("target") not in (None, "esp32s3"):
        raise pytest.UsageError("The physical fixture requires the ESP32-S3 XIAOML Kit")
    return suites


def pytest_configure(config):
    selected_suites(config)


@pytest.fixture(scope="session")
def suite(request):
    return request.param


@pytest.fixture(scope="session")
def run_on(pytestconfig):
    return pytestconfig.getoption("run_on")


@pytest.fixture(scope="session")
def target(request):
    return request.param


def pytest_generate_tests(metafunc):
    if "suite" in metafunc.fixturenames:
        metafunc.parametrize("suite", selected_suites(metafunc.config), indirect=True, scope="session")
    if "target" in metafunc.fixturenames:
        mode = metafunc.config.getoption("run_on")
        chip = metafunc.config.getoption("target") or ("linux" if mode == "host" else "esp32s3")
        metafunc.parametrize("target", [chip], indirect=True, scope="session")


@pytest.fixture(scope="session")
def app_path(pytestconfig, run_on):
    native = Path(__file__).parent
    default = native.parent / "host" if run_on == "host" else native
    return str(Path(pytestconfig.getoption("app_path") or default).resolve())


@pytest.fixture(scope="session")
def build_dir(pytestconfig, app_path, target, suite):
    app = Path(app_path)
    profile = suite
    default_build = f"build_{target}_{profile}"
    explicit_build = pytestconfig.getoption("build_dir")
    if explicit_build and len(selected_suites(pytestconfig)) > 1:
        raise pytest.UsageError("An explicit --build-dir requires selecting one --suite")
    build = (app / (explicit_build or default_build)).resolve()
    build.mkdir(parents=True, exist_ok=True)
    defaults = [app / "sdkconfig.defaults"]
    chip_profile = app / f"sdkconfig.ci.{target}"
    if chip_profile.is_file():
        defaults.append(chip_profile)
    if target != "linux":
        defaults.append(app / f"sdkconfig.suite.{profile}")
    command = ["idf.py"]
    if target == "linux":
        command.append("--preview")
    command.extend(
        [
            "-C",
            str(app),
            "-B",
            str(build),
            f"-DIDF_TARGET={target}",
            f"-DSDKCONFIG={build / 'sdkconfig'}",
            f"-DSDKCONFIG_DEFAULTS={';'.join(map(str, defaults))}",
        ]
    )
    if target == "linux":
        cxx = os.environ.get("CXX") or shutil.which("g++-16")
        if cxx:
            command.append(f"-DCMAKE_CXX_COMPILER={cxx}")
        cc = os.environ.get("CC")
        if not cc and sys.platform == "darwin":
            cc = shutil.which("clang", path=os.defpath)
        if cc:
            command.extend([f"-DCMAKE_C_COMPILER={cc}", f"-DCMAKE_ASM_COMPILER={cc}"])
    command.append("build")
    if target != "linux":
        command.extend(["merge-bin", "-o", str(build / "merged-binary.bin")])
    stamp = build / "platform-test-profile"
    if stamp.exists() and stamp.read_text().strip() != f"{target}:{profile}":
        raise pytest.UsageError("Build directory belongs to a different target/profile; use a separate directory")
    stamp.write_text(f"{target}:{profile}\n")
    log_path = build / "pytest-build.log"
    logging.info("Building %s for %s; log: %s", app.name, target, log_path)
    with log_path.open("w") as log:
        result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        pytest.fail(
            f"Build failed; log: {log_path}\n{log_path.read_text(errors='replace')[-6000:]}",
            pytrace=False,
        )
    expected = {
        "core": "CONFIG_PLATFORM_TEST_EMULATOR=y",
        "unit": "CONFIG_IDF_TARGET_LINUX=y",
        "hardware": "CONFIG_PLATFORM_TEST_HARDWARE=y",
    }[profile]
    if expected not in (build / "sdkconfig").read_text().splitlines():
        pytest.fail(
            f"Build configuration does not select {profile}; use a fresh build directory. "
            f"Expected {expected} in {build / 'sdkconfig'}",
            pytrace=False,
        )
    return str(build)


@pytest.fixture
def embedded_services(run_on):
    return "esp,idf" if run_on == "target" else "idf"
