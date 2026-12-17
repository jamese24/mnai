#!/usr/bin/env python3
"""Privacy-scrubbed cross-platform hardware, OS, and C toolchain environment collector.

Standard library only. Never reads or emits hostnames, usernames, serial numbers,
hardware UUIDs, provisioning UDIDs, IP/MAC addresses, or local filesystem paths.
"""
from __future__ import annotations

import ctypes
import json
import os
import platform
import re
import shutil
import subprocess
from pathlib import Path

# Public Apple Silicon Mac model identifier -> (official_marketing_name, release_year)
# Covers Apple Silicon Macs through M4-era identifiers; unknown IDs fall back cleanly without guessing a year.
APPLE_MAC_MODELS: dict[str, tuple[str, int]] = {
    "MacBookAir10,1": ("MacBook Air (M1, 2020)", 2020),
    "MacBookPro17,1": ("MacBook Pro (13-inch, M1, 2020)", 2020),
    "Macmini9,1": ("Mac mini (M1, 2020)", 2020),
    "iMac21,1": ("iMac (24-inch, M1, 2021)", 2021),
    "iMac21,2": ("iMac (24-inch, M1, 2021)", 2021),
    "MacBookPro18,1": ("MacBook Pro (16-inch, M1 Pro, 2021)", 2021),
    "MacBookPro18,2": ("MacBook Pro (16-inch, M1 Max, 2021)", 2021),
    "MacBookPro18,3": ("MacBook Pro (14-inch, M1 Pro, 2021)", 2021),
    "MacBookPro18,4": ("MacBook Pro (14-inch, M1 Max, 2021)", 2021),
    "Mac13,1": ("Mac Studio (M1 Max, 2022)", 2022),
    "Mac13,2": ("Mac Studio (M1 Ultra, 2022)", 2022),
    "Mac14,2": ("MacBook Air (M2, 2022)", 2022),
    "Mac14,7": ("MacBook Pro (13-inch, M2, 2022)", 2022),
    "Mac14,3": ("Mac mini (M2, 2023)", 2023),
    "Mac14,12": ("Mac mini (M2 Pro, 2023)", 2023),
    "Mac14,5": ("MacBook Pro (14-inch, M2 Max, 2023)", 2023),
    "Mac14,6": ("MacBook Pro (16-inch, M2 Max, 2023)", 2023),
    "Mac14,9": ("MacBook Pro (14-inch, M2 Pro, 2023)", 2023),
    "Mac14,10": ("MacBook Pro (16-inch, M2 Pro, 2023)", 2023),
    "Mac14,13": ("Mac Studio (M2 Max, 2023)", 2023),
    "Mac14,14": ("Mac Studio (M2 Ultra, 2023)", 2023),
    "Mac14,8": ("Mac Pro (2023)", 2023),
    "Mac14,15": ("MacBook Air (15-inch, M2, 2023)", 2023),
    "Mac15,3": ("MacBook Pro (14-inch, M3, 2023)", 2023),
    "Mac15,4": ("iMac (24-inch, M3, 2023)", 2023),
    "Mac15,5": ("iMac (24-inch, M3, 2023)", 2023),
    "Mac15,6": ("MacBook Pro (14-inch, M3 Pro, 2023)", 2023),
    "Mac15,7": ("MacBook Pro (16-inch, M3 Pro, 2023)", 2023),
    "Mac15,8": ("MacBook Pro (14-inch, M3 Max, 2023)", 2023),
    "Mac15,9": ("MacBook Pro (16-inch, M3 Max, 2023)", 2023),
    "Mac15,10": ("MacBook Pro (14-inch, M3 Max, 2023)", 2023),
    "Mac15,11": ("MacBook Pro (16-inch, M3 Max, 2023)", 2023),
    "Mac15,12": ("MacBook Air (13-inch, M3, 2024)", 2024),
    "Mac15,13": ("MacBook Air (15-inch, M3, 2024)", 2024),
    "Mac16,1": ("MacBook Pro (14-inch, M4, 2024)", 2024),
    "Mac16,2": ("iMac (24-inch, M4, 2024)", 2024),
    "Mac16,3": ("iMac (24-inch, M4, 2024)", 2024),
    "Mac16,5": ("MacBook Pro (16-inch, M4 Max, 2024)", 2024),
    "Mac16,6": ("MacBook Pro (14-inch, M4 Max, 2024)", 2024),
    "Mac16,7": ("MacBook Pro (16-inch, M4 Pro, 2024)", 2024),
    "Mac16,8": ("MacBook Pro (14-inch, M4 Pro, 2024)", 2024),
    "Mac16,9": ("Mac Studio (M4 Max, 2025)", 2025),
    "Mac16,10": ("Mac mini (M4, 2024)", 2024),
    "Mac16,11": ("Mac mini (M4 Pro, 2024)", 2024),
    "Mac16,12": ("MacBook Air (13-inch, M4, 2025)", 2025),
    "Mac16,13": ("MacBook Air (15-inch, M4, 2025)", 2025),
    "Mac15,14": ("Mac Studio (M3 Ultra, 2025)", 2025),
}

_SAFE_TEXT_RE = re.compile(r"^[A-Za-z0-9 ._+/(),:@-]+$")
_UUID_RE = re.compile(r"\b[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\b")
_LONG_HEX_RE = re.compile(r"\b[0-9a-fA-F]{16,}\b")
_MAC_ADDR_RE = re.compile(r"\b(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}\b")
_PAREN_PATH_RE = re.compile(r"\s*\((?:/|[A-Za-z]:\\|\\\\)[^)]*\)")
_PATH_TOKEN_RE = re.compile(r"(?:^|\s)(?:/[A-Za-z0-9._-]+(?:/[A-Za-z0-9._-]+)+|[A-Za-z]:\\|\\\\)")
_EMAIL_OR_USER_RE = re.compile(r"\b\S+@\S+\b")
_DMI_PLACEHOLDERS = {
    "to be filled by o.e.m.",
    "default string",
    "system product name",
    "not specified",
    "not available",
    "none",
    "n/a",
    "unknown",
}


_KNOWN_SYSTEMS = {
    "darwin": "Darwin",
    "linux": "Linux",
    "windows": "Windows",
    "freebsd": "FreeBSD",
    "openbsd": "OpenBSD",
    "netbsd": "NetBSD",
}
_KNOWN_MACHINES = {
    "arm64": "arm64",
    "aarch64": "arm64",
    "x86_64": "x86_64",
    "amd64": "x86_64",
    "i386": "i386",
    "i686": "i686",
    "riscv64": "riscv64",
    "ppc64le": "ppc64le",
    "s390x": "s390x",
}
_LINUX_DISTRO_RE = re.compile(
    r"^(Ubuntu|Debian GNU/Linux|Debian|Fedora Linux|Fedora|Arch Linux|Alpine Linux|"
    r"Red Hat Enterprise Linux|Rocky Linux|AlmaLinux|CentOS Stream|CentOS Linux|"
    r"openSUSE Tumbleweed|openSUSE Leap|SUSE Linux Enterprise|NixOS|Gentoo|"
    r"Pop!_OS|Linux Mint|Manjaro Linux|Amazon Linux|Oracle Linux|Kali GNU/Linux|"
    r"Void Linux|CachyOS|EndeavourOS)\b(?:\s+(\d+(?:\.\d+){0,3})(?:\s+(LTS))?)?",
    re.IGNORECASE,
)
_LINUX_DMI_VENDOR_RE = re.compile(
    r"^(ThinkPad|ThinkStation|ThinkCentre|Dell|XPS|Precision|Latitude|OptiPlex|PowerEdge|"
    r"HP|EliteBook|ZBook|ProBook|Surface|Framework|System76|ASUS|ROG|ZenBook|MSI|Acer|Lenovo|"
    r"Raspberry Pi|Google Compute Engine|Amazon EC2|Standard PC|KVM|QEMU|VMware|VirtualBox)\b",
    re.IGNORECASE,
)
_LINUX_DMI_SAFE_MODEL_WORDS = {
    "thinkpad", "thinkstation", "thinkcentre", "dell", "xps", "precision", "latitude", "optiplex", "poweredge",
    "hp", "elitebook", "zbook", "probook", "fury", "firefly", "power", "studio", "surface", "laptop", "book",
    "framework", "system76", "oryx", "darter", "galago", "lemur", "gazelle", "serval", "pangolin", "thelio",
    "asus", "rog", "zenbook", "vivobook", "strix", "zephyrus", "msi", "acer", "swift", "aspire", "lenovo",
    "yoga", "carbon", "nano", "ultra", "pro", "air", "plus", "max", "mini", "tower", "desktop", "server",
    "gen", "model", "pi", "raspberry", "standard", "pc", "google", "compute", "engine", "amazon", "ec2",
    "kvm", "qemu", "vmware", "virtualbox", "virtual", "machine", "platform", "edition", "series", "mobile",
    "intel", "amd", "arm", "nvidia", "ryzen", "core", "xeon", "epyc", "inch", "2-in-1",
}
_LINUX_DMI_MODEL_CODE_RE = re.compile(
    r"^(?:[0-9]{1,5}(?:\.[0-9]+)?[A-Za-z]?|[A-Za-z]{1,3}[0-9]{1,5}[A-Za-z]?|v[0-9]{1,2}|G[0-9]{1,2}|"
    r"i440FX|Q35|PC-Q35|PC-i440FX)$",
    re.IGNORECASE,
)
_SERIAL_LIKE_TOKEN_RE = re.compile(r"\b(?=[A-Za-z0-9-]{8,}\b)(?=[A-Za-z0-9-]*\d)(?=[A-Za-z0-9-]*[A-Za-z])[A-Za-z0-9-]+\b")


def sanitize_system_name(val: str | None) -> str:
    low = str(val or "").strip().lower()
    return _KNOWN_SYSTEMS.get(low, "Unknown")


def sanitize_machine_name(val: str | None) -> str:
    low = str(val or "").strip().lower()
    return _KNOWN_MACHINES.get(low, "unknown")


def sanitize_metadata_str(val: str | None, max_len: int = 80, allow_slash: bool = False) -> str | None:
    """Strictly validate and scrub a metadata string; return None if unsafe or identifying."""
    if val is None:
        return None
    s = " ".join(str(val).strip().split())
    if not s or len(s) > max_len:
        return None
    if "\\" in s:
        return None
    if not allow_slash and "/" in s:
        return None
    if _PATH_TOKEN_RE.search(s) or _UUID_RE.search(s) or _LONG_HEX_RE.search(s) or _MAC_ADDR_RE.search(s):
        return None
    if _EMAIL_OR_USER_RE.search(s):
        return None
    if not _SAFE_TEXT_RE.match(s):
        return None
    return s


def sanitize_kernel_version(sysname: str, release: str) -> str:
    """Emit only '<System> <major.minor[.patch]>' without custom/local build tags."""
    sys_clean = sanitize_metadata_str(sysname, max_len=32) or "Unknown"
    m = re.match(r"^\s*(\d+(?:\.\d+){0,2})", str(release or ""))
    if m:
        return f"{sys_clean} {m.group(1)}"
    return sys_clean


def parse_compiler_banner(raw: str) -> str | None:
    """Extract only recognized compiler family + numeric version; drop all free-text paths/tags."""
    if not raw:
        return None
    first = raw.splitlines()[0].strip()
    if not first:
        return None
    first = _PAREN_PATH_RE.sub("", first).strip()
    patterns = (
        (r"Apple\s+clang\s+version\s+(\d+(?:\.\d+){1,3})", "Apple clang"),
        (r"\bclang\s+version\s+(\d+(?:\.\d+){1,3})", "clang"),
        (r"\b(?:gcc|cc|g\+\+)\b.*?\b(\d+\.\d+(?:\.\d+)?)\b", "gcc"),
        (r"Microsoft\s*\(R\).*?Compiler\s+Version\s+(\d+(?:\.\d+){1,3})", "MSVC"),
        (r"\bzig\s+cc\b.*?(\d+\.\d+(?:\.\d+)?)", "zig cc"),
        (r"\btcc\s+version\s+(\d+(?:\.\d+){1,3})", "tcc"),
    )
    for pat, family in patterns:
        m = re.search(pat, first, re.IGNORECASE)
        if m:
            return f"{family} {m.group(1)}"
    return None


def _run_text(cmd: list[str], timeout: float = 5.0) -> str | None:
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, check=False)
        if p.returncode == 0:
            out = (p.stdout or "").strip()
            return out if out else None
    except (FileNotFoundError, subprocess.SubprocessError, OSError):
        return None
    return None


def _run_int(cmd: list[str], timeout: float = 5.0) -> int | None:
    s = _run_text(cmd, timeout=timeout)
    if s is None:
        return None
    try:
        return int(s.strip())
    except ValueError:
        return None


def platform_label(sysname: str | None = None, mach: str | None = None) -> str:
    s = sanitize_system_name(platform.system() if sysname is None else sysname).lower()
    m = sanitize_machine_name(platform.machine() if mach is None else mach)
    return f"{s}-{m}"


def detect_c_compiler() -> str | None:
    candidates: list[list[str]] = []
    cc_env = os.environ.get("CC", "").strip()
    if cc_env:
        candidates.append([cc_env, "--version"])
    for tool in ("cc", "clang", "gcc"):
        if shutil.which(tool):
            candidates.append([tool, "--version"])
    if os.name == "nt" and shutil.which("cl"):
        candidates.append(["cl"])
    for cmd in candidates:
        try:
            p = subprocess.run(cmd, capture_output=True, text=True, timeout=5, check=False)
            raw = ((p.stdout or "") + "\n" + (p.stderr or "")).strip()
            parsed = parse_compiler_banner(raw)
            if parsed:
                return parsed
        except (FileNotFoundError, subprocess.SubprocessError, OSError):
            continue
    return None


def _parse_agx_gpu_cores(ioreg_out: str | None) -> int | None:
    if not ioreg_out:
        return None
    m = re.search(r'"gpu-core-count"\s*=\s*(\d+)', ioreg_out)
    if m:
        try:
            val = int(m.group(1))
            return val if 1 <= val <= 512 else None
        except ValueError:
            return None
    return None


def _collect_macos() -> tuple[dict, dict]:
    # Never invoke system_profiler SPHardwareDataType (which emits serial/UUID/UDID).
    # Query only specific non-identifying sw_vers / sysctl / AGXAccelerator keys.
    os_name = sanitize_metadata_str(_run_text(["sw_vers", "-productName"]), max_len=32) or "macOS"
    os_ver = sanitize_metadata_str(_run_text(["sw_vers", "-productVersion"]) or platform.mac_ver()[0], max_len=24) or "unknown"
    os_build = sanitize_metadata_str(_run_text(["sw_vers", "-buildVersion"]), max_len=24)
    os_info = {
        "name": os_name,
        "version": os_ver,
        "build": os_build,
        "kernel": sanitize_kernel_version(platform.system(), platform.release()),
    }

    raw_model_id = _run_text(["sysctl", "-n", "hw.model"])
    model_id = raw_model_id if (raw_model_id and re.match(r"^[A-Za-z]+[0-9]+,[0-9]+$", raw_model_id)) else None
    chip = sanitize_metadata_str(_run_text(["sysctl", "-n", "machdep.cpu.brand_string"]), max_len=64)
    cpu_total = _run_int(["sysctl", "-n", "hw.ncpu"]) or os.cpu_count()
    cpu_perf = _run_int(["sysctl", "-n", "hw.perflevel0.logicalcpu"])
    cpu_eff = _run_int(["sysctl", "-n", "hw.perflevel1.logicalcpu"])
    mem_bytes = _run_int(["sysctl", "-n", "hw.memsize"])
    mem_gb = round(mem_bytes / (1024**3)) if mem_bytes else None

    model_name = None
    model_year = None
    if model_id and model_id in APPLE_MAC_MODELS:
        model_name, model_year = APPLE_MAC_MODELS[model_id]

    gpu_cores = _parse_agx_gpu_cores(_run_text(["ioreg", "-rc", "AGXAccelerator", "-d", "1"], timeout=5.0))

    hw_info = {
        "model_name": model_name or "Apple Mac",
        "model_identifier": model_id,
        "model_year": model_year,
        "chip": chip,
        "cpu_cores_total": cpu_total,
        "cpu_cores_performance": cpu_perf,
        "cpu_cores_efficiency": cpu_eff,
        "gpu_cores": gpu_cores,
        "memory_gb": mem_gb,
    }
    return os_info, hw_info


def _parse_linux_os_release(text: str) -> tuple[str, str | None]:
    kv = {}
    for ln in text.splitlines():
        if "=" in ln and not ln.startswith("#"):
            k, v = ln.split("=", 1)
            kv[k.strip()] = v.strip().strip('"').strip("'")
    raw_ver = kv.get("VERSION_ID")
    ver = raw_ver if (raw_ver and re.match(r"^[0-9]+(?:\.[0-9]+){0,3}$", raw_ver)) else None
    for key in ("PRETTY_NAME", "NAME"):
        cand = sanitize_metadata_str(kv.get(key), max_len=64, allow_slash=True)
        if not cand:
            continue
        m = _LINUX_DISTRO_RE.match(cand)
        if m:
            distro = m.group(1)
            mver = m.group(2) or ver
            lts = " LTS" if m.group(3) else ""
            if mver and mver not in distro:
                return f"{distro} {mver}{lts}", (ver or mver)
            return distro, ver
    return "Linux", ver


def _parse_linux_dmi_product(text: str) -> str | None:
    cand = " ".join(text.strip().split())
    if not cand or cand.lower() in _DMI_PLACEHOLDERS:
        return None
    clean = sanitize_metadata_str(cand, max_len=48)
    if not clean or not _LINUX_DMI_VENDOR_RE.match(clean):
        return None
    # Reject serial/asset-tag-like mixed alphanumeric tokens >= 8 chars
    if _SERIAL_LIKE_TOKEN_RE.search(clean):
        return None
    # Reject arbitrary free-text tokens (e.g., org/department/owner words) outside hardware model vocabulary
    for tok in clean.split():
        bare = tok.strip("(),")
        if not bare:
            continue
        if bare.lower() in _LINUX_DMI_SAFE_MODEL_WORDS or _LINUX_DMI_MODEL_CODE_RE.match(bare):
            continue
        return None
    return clean


def _collect_linux() -> tuple[dict, dict]:
    os_name = "Linux"
    os_ver = None
    os_rel = Path("/etc/os-release")
    if os_rel.is_file():
        os_name, os_ver = _parse_linux_os_release(os_rel.read_text("utf-8", errors="replace"))
    os_info = {
        "name": os_name,
        "version": os_ver,
        "build": None,
        "kernel": sanitize_kernel_version(platform.system(), platform.release()),
    }

    chip = None
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.is_file():
        for ln in cpuinfo.read_text("utf-8", errors="replace").splitlines():
            low = ln.lower()
            if low.startswith("model name") or low.startswith("hardware"):
                parts = ln.split(":", 1)
                if len(parts) == 2 and parts[1].strip():
                    chip = sanitize_metadata_str(parts[1].strip(), max_len=80)
                    if chip:
                        break
    if not chip:
        chip = sanitize_metadata_str(platform.processor() or platform.machine(), max_len=64)

    mem_gb = None
    meminfo = Path("/proc/meminfo")
    if meminfo.is_file():
        for ln in meminfo.read_text("utf-8", errors="replace").splitlines():
            if ln.startswith("MemTotal:"):
                toks = ln.split()
                if len(toks) >= 2 and toks[1].isdigit():
                    mem_gb = round(int(toks[1]) / (1024 * 1024), 1)
                    if abs(mem_gb - round(mem_gb)) < 0.15:
                        mem_gb = int(round(mem_gb))
                break

    model_name = None
    dmi = Path("/sys/devices/virtual/dmi/id/product_name")
    if dmi.is_file():
        try:
            model_name = _parse_linux_dmi_product(dmi.read_text("utf-8", errors="replace"))
        except OSError:
            pass

    hw_info = {
        "model_name": model_name,
        "model_identifier": None,
        "model_year": None,
        "chip": chip,
        "cpu_cores_total": os.cpu_count(),
        "cpu_cores_performance": None,
        "cpu_cores_efficiency": None,
        "gpu_cores": None,
        "memory_gb": mem_gb,
    }
    return os_info, hw_info


def _collect_windows() -> tuple[dict, dict]:
    ver_m = re.match(r"^\s*(\d+(?:\.\d+){0,3})", str(platform.version() or ""))
    rel_clean = sanitize_metadata_str(platform.release(), max_len=24)
    os_info = {
        "name": "Windows",
        "version": ver_m.group(1) if ver_m else None,
        "build": rel_clean,
        "kernel": sanitize_kernel_version("Windows", platform.release()),
    }
    mem_gb = None
    try:
        class _MEMSTAT(ctypes.Structure):
            _fields_ = [
                ("dwLength", ctypes.c_ulong),
                ("dwMemoryLoad", ctypes.c_ulong),
                ("ullTotalPhys", ctypes.c_ulonglong),
                ("ullAvailPhys", ctypes.c_ulonglong),
                ("ullTotalPageFile", ctypes.c_ulonglong),
                ("ullAvailPageFile", ctypes.c_ulonglong),
                ("ullTotalVirtual", ctypes.c_ulonglong),
                ("ullAvailVirtual", ctypes.c_ulonglong),
                ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
            ]

        st = _MEMSTAT()
        st.dwLength = ctypes.sizeof(st)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(st)):  # type: ignore[attr-defined]
            mem_gb = round(st.ullTotalPhys / (1024**3))
    except Exception:
        pass

    hw_info = {
        "model_name": None,
        "model_identifier": None,
        "model_year": None,
        "chip": sanitize_metadata_str(platform.processor() or platform.machine(), max_len=80),
        "cpu_cores_total": os.cpu_count(),
        "cpu_cores_performance": None,
        "cpu_cores_efficiency": None,
        "gpu_cores": None,
        "memory_gb": mem_gb,
    }
    return os_info, hw_info


def format_host_summary(env: dict) -> str:
    hw = env.get("hardware") or {}
    osi = env.get("os") or {}
    tc = env.get("toolchain") or {}

    parts: list[str] = []
    mname = hw.get("model_name")
    mid = hw.get("model_identifier")
    if mname and mid:
        if str(mname).endswith(")"):
            parts.append(f"{str(mname)[:-1]}; {mid})")
        else:
            parts.append(f"{mname} ({mid})")
    elif mname:
        parts.append(str(mname))
    elif mid:
        parts.append(str(mid))

    chip = hw.get("chip")
    cores_tot = hw.get("cpu_cores_total")
    p_c = hw.get("cpu_cores_performance")
    e_c = hw.get("cpu_cores_efficiency")
    gpu_c = hw.get("gpu_cores")
    core_bits: list[str] = []
    if cores_tot:
        if p_c and e_c:
            core_bits.append(f"{cores_tot}-core CPU: {p_c}P+{e_c}E")
        else:
            core_bits.append(f"{cores_tot}-core CPU")
    if gpu_c:
        core_bits.append(f"{gpu_c}-core GPU")
    if chip and core_bits:
        parts.append(f"{chip} ({', '.join(core_bits)})")
    elif chip:
        parts.append(str(chip))
    elif core_bits:
        parts.append(", ".join(core_bits))

    if hw.get("memory_gb"):
        parts.append(f"{hw['memory_gb']} GB RAM")

    os_str = osi.get("name") or env.get("system") or "unknown"
    if osi.get("version") and str(osi["version"]) not in str(os_str):
        os_str = f"{os_str} {osi['version']}"
    if osi.get("build"):
        os_str = f"{os_str} ({osi['build']})"
    parts.append(os_str)

    cc_str = tc.get("host_default_compiler") or tc.get("compiler")
    if cc_str:
        parts.append(f"host cc: {cc_str}")
    return ", ".join(parts)


def collect_host_environment() -> dict:
    sys_clean = sanitize_system_name(platform.system())
    mach_clean = sanitize_machine_name(platform.machine())
    sysname = platform.system().lower()
    if sysname == "darwin":
        os_info, hw_info = _collect_macos()
    elif sysname == "linux":
        os_info, hw_info = _collect_linux()
    elif sysname == "windows":
        os_info, hw_info = _collect_windows()
    else:
        os_info = {
            "name": sys_clean,
            "version": None,
            "build": None,
            "kernel": sanitize_kernel_version(sys_clean, platform.release()),
        }
        hw_info = {
            "model_name": None,
            "model_identifier": None,
            "model_year": None,
            "chip": mach_clean if mach_clean != "unknown" else None,
            "cpu_cores_total": os.cpu_count(),
            "cpu_cores_performance": None,
            "cpu_cores_efficiency": None,
            "gpu_cores": None,
            "memory_gb": None,
        }

    cc_name = detect_c_compiler()
    env = {
        "label": platform_label(sys_clean, mach_clean),
        "system": sys_clean,
        "machine": mach_clean,
        "cpu_count": os.cpu_count(),
        "python_version": platform.python_version(),
        "os": os_info,
        "hardware": hw_info,
        "toolchain": {
            "host_default_compiler": cc_name,
            "compiler_role": "host_default_cc_not_guaranteed_binary_builder",
            "python_version": platform.python_version(),
        },
    }
    env["summary_line"] = format_host_summary(env)
    return env


if __name__ == "__main__":
    print(json.dumps(collect_host_environment(), indent=2))
