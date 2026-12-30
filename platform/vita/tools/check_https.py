#!/usr/bin/env python3
"""🟢 HOW IT WORKS: compiles only mbedTLS (the library for secure connections) for the Vita, and looks which outside functions it wants.
   Each of them must be in loader/default_dynlib.c. This takes a minute instead of an hour.
🔴 DEBUG: "not in the loader"? Add the name twice to loader/default_dynlib.c: once as "extern int name();" and once in the table."""
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
TLS = ROOT / "thirdparty/mbedtls"
PSA = TLS / "tf-psa-crypto"
TOOL = os.environ["VITASDK"] + "/bin/arm-vita-eabi-"
FOLDERS = [TLS / "godot", TLS / "include", TLS / "library", PSA / "include", ROOT / "platform/vita",
           *(PSA / d for d in ("drivers/builtin/include", "drivers/builtin/src", "platform", "utilities", "extras", "dispatch", "core"))]
FLAGS = ["-c", "-Os", "-fPIC", "-w", "-mfpu=neon", "-mfloat-abi=hard", "-mcpu=cortex-a9", "-DVITA_ENABLED", "-DTHREADS_ENABLED",
         '-DTF_PSA_CRYPTO_CONFIG_FILE="godot_psa_config.h"', '-DMBEDTLS_CONFIG_FILE="godot_mbedtls_config.h"', *(f"-I{f}" for f in FOLDERS)]


def compile_one(job):
    """Compiles one file. Gives back the error text, or nothing."""
    source, target = job
    done = subprocess.run([TOOL + "gcc", *FLAGS, str(source), "-o", str(target)], capture_output=True, text=True)
    return f"{source.name}:\n{done.stderr[-1500:]}" if done.returncode else ""


def main():
    text = (ROOT / "modules/mbedtls/SCsub").read_text()
    names = re.findall(r'"((?:drivers|extras|platform|utilities|core|library)/[\w/]+\.c)"', text)
    sources = [(TLS if n.startswith("library/") else PSA) / n for n in names]
    with tempfile.TemporaryDirectory() as folder:
        jobs = [(s, pathlib.Path(folder) / f"{i}.o") for i, s in enumerate(sources)]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            errors = [e for e in pool.map(compile_one, jobs) if e]
        if errors:
            sys.exit("\n".join(errors))
        listing = subprocess.run([TOOL + "nm", *(str(o) for _, o in jobs)], capture_output=True, text=True, check=True).stdout
    wanted = set(re.findall(r"^ +U (\w+)$", listing, re.M))
    made = set(re.findall(r"^[0-9a-f]+ [TDBRVWC] (\w+)$", listing, re.M))
    ours = set(re.findall(r'\{\s*"([^"\n]+)"\s*,', (ROOT / "platform/vita/loader/default_dynlib.c").read_text()))
    # These come from the compiler itself or from Godot.
    missing = sorted(n for n in wanted - made - ours if not n.startswith(("__aeabi", "_GLOBAL_OFFSET", "godot_", "mbedtls_platform_get_entropy", "mbedtls_ms_time")))
    print(len(jobs), "files compiled.", "Not in the loader:", missing or "nothing")
    sys.exit(1 if missing else 0)


main()
