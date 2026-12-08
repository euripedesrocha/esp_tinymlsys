import os
import subprocess
import sys


def action_extensions(base_actions, project_path):
    default_target = "esp32s3"
    project_dir = os.path.realpath(project_path)
    component_dir = os.path.realpath(os.path.join(project_dir, "..", ".."))
    repo_dir = os.path.realpath(os.path.join(component_dir, ".."))
    idf_py = os.path.join(os.environ["IDF_PATH"], "tools", "idf.py")
    build_root = os.path.join(repo_dir, "build")
    analyzer_build_dir = os.path.join(build_root, "esp_memory_verify_gcc_analyzer")
    analyzer_sdkconfig = os.path.join(build_root, "esp_memory_verify_gcc_analyzer.sdkconfig")

    def run_step(title, command, env=None):
        print(f"Running {title}...")
        subprocess.run(command, check=True, env=env)

    def build_command(build_dir, sdkconfig_path, sdkconfig_defaults=None):
        command = [
            sys.executable,
            idf_py,
            "-C",
            project_dir,
            "-B",
            build_dir,
            "-D",
            f"IDF_TARGET={default_target}",
            "-D",
            f"SDKCONFIG={sdkconfig_path}",
        ]
        if sdkconfig_defaults is not None:
            command.extend(["-D", f"SDKCONFIG_DEFAULTS={sdkconfig_defaults}"])
        return command

    def prepare_build_dir(build_dir, sdkconfig_path, sdkconfig_defaults=None, env=None):
        os.makedirs(build_root, exist_ok=True)
        run_step(
            f"set target for {os.path.basename(build_dir)}",
            build_command(build_dir, sdkconfig_path, sdkconfig_defaults)
            + ["set-target", default_target],
            env=env,
        )

    def verify(action, ctx, args):
        print(
            "Skipping clang-tidy: esp-clang does not yet support C++26 -fcontracts "
            "(check not passed; running GCC -fanalyzer + -Werror)."
        )

        analyzer_defaults = "sdkconfig.defaults;sdkconfig.analyzer.defaults"
        prepare_build_dir(analyzer_build_dir, analyzer_sdkconfig, analyzer_defaults)
        run_step(
            "gcc static analyzer",
            build_command(analyzer_build_dir, analyzer_sdkconfig, analyzer_defaults)
            + ["build"],
        )

    return {
        "version": "1.0.0",
        "actions": {
            "verify": {
                "callback": verify,
                "help": "Run GCC static analyzer and strict warning checks for this library.",
            }
        },
    }
