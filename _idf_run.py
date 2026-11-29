# -*- coding: utf-8 -*-
"""本地调用 idf.py 的最小环境包装：剥离 MSYS 变量 + 手工拼 IDF 环境。
用法：python idf_build.py <idf.py 参数...>
"""
import os
import subprocess
import sys

IDF_PATH = r"D:\Espressif\frameworks\esp-idf-v5.5.6"
PYENV = r"D:\Espressif\python_env\idf5.5_py3.11_env"

TOOLCHAIN = r"D:\Espressif\tools\xtensa-esp-elf\esp-14.2.0_20260121\xtensa-esp-elf\bin"
CMAKE = r"D:\Espressif\tools\cmake\3.30.2\bin"
NINJA = r"D:\Espressif\tools\ninja\1.12.1"
CCACHE = r"D:\Espressif\tools\ccache\4.12.1"
ROM_ELFS = r"D:\Espressif\tools\esp-rom-elfs\20260528"

env = dict(os.environ)
for k in ("MSYSTEM", "OSTYPE", "SHELL"):
    env.pop(k, None)

env["IDF_PATH"] = IDF_PATH
env["IDF_PYTHON_ENV_PATH"] = PYENV
env["ESP_ROM_ELF_DIR"] = ROM_ELFS + os.sep
env["ESP_IDF_VERSION"] = "5.5"      # esp_wifi_remote 的 orsource 依赖此环境变量
env["PATH"] = os.pathsep.join([
    os.path.join(IDF_PATH, "tools"),
    os.path.join(PYENV, "Scripts"),
    TOOLCHAIN, CMAKE, NINJA, CCACHE,
    env.get("PATH", ""),
])

cmd = [os.path.join(PYENV, "Scripts", "python.exe"),
       os.path.join(IDF_PATH, "tools", "idf.py")] + sys.argv[1:]

sys.exit(subprocess.call(cmd, env=env))
