"""Build static x86 libcurl (Schannel, WebSockets) and zlib into build/curl/ and build/zlib/."""

from dataclasses import dataclass
import hashlib
from http.client import HTTPException
import io
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.request import urlopen
import zipfile


ROOT = Path(__file__).resolve().parents[1]
SYSTEM_LIBS = ("ws2_32.lib", "iphlpapi.lib", "bcrypt.lib", "advapi32.lib", "crypt32.lib", "secur32.lib")


@dataclass(frozen=True)
class SourceZip:
    prefix: Path
    directory: str
    url: str
    sha256: str


# Published digest: https://github.com/curl/curl/releases/tag/curl-8_23_0
CURL = SourceZip(ROOT / "build/curl", "curl-8.23.0", "https://curl.se/download/curl-8.23.0.zip",
                 "85477fe11408471285f38a601e7c6f53470d13be9a5a316919b071ad02e68213")
ZLIB = SourceZip(ROOT / "build/zlib", "zlib-1.4", "https://github.com/madler/zlib/releases/download/v1.4/zlib14.zip",
                 "38bc7ed1c8ac3c870a159623deacf74a46c393ae1ad23f1dca1ed8e272deb058")


def prepare_source(archive, release):
    cached = release.prefix / release.url.rsplit("/", 1)[-1]
    source = release.prefix / release.directory
    if archive or cached.is_file():
        data = (archive or cached).read_bytes()
    else:
        print(f"Downloading {release.url}", flush=True)
        try:
            with urlopen(release.url, timeout=60) as response:
                data = response.read()
        except (OSError, HTTPException) as exc:
            raise ValueError(f"Cannot download {release.url}: {exc}. For an offline build, supply {cached.name}.") from exc
    if hashlib.sha256(data).hexdigest() != release.sha256:
        raise ValueError(f"SHA-256 mismatch for {archive or cached.name}; expected {release.sha256}")
    with tempfile.TemporaryDirectory(dir=release.prefix) as temporary:
        staging = Path(temporary)
        if archive or not cached.is_file():
            download = staging / cached.name
            download.write_bytes(data)
            download.replace(cached)
        if not source.is_dir():
            with zipfile.ZipFile(io.BytesIO(data)) as package:
                package.extractall(staging)
            try:
                (staging / release.directory).rename(source)
            except OSError:
                if not source.is_dir():  # Another build may have published the verified tree.
                    raise
    return source


def build_static(release, target, options, sdk, jobs, archive):
    cflags = "/Brepro /utf-8"
    if sdk is None:
        if os.environ.get("VSCMD_ARG_TGT_ARCH", "").lower() != "x86":
            raise ValueError("Supply an x86 xwin SDK directory or run in an x86 Native Tools Command Prompt for Visual Studio")
        toolchain = ["-DCMAKE_C_COMPILER=cl"]
    else:
        if not (sdk / "crt/lib/x86/libcmt.lib").is_file():
            raise ValueError(f"Missing x86 MSVC SDK libraries in {sdk}")
        includes = ("crt/include", "sdk/include/ucrt", "sdk/include/shared", "sdk/include/um")
        libdirs = ("crt/lib/x86", "sdk/lib/ucrt/x86", "sdk/lib/um/x86")
        # CMake 3.18 does not pass CMAKE_C_COMPILER_TARGET to clang-cl. curl still reads it for its OS string.
        cflags += " --target=i686-pc-windows-msvc /X " + " ".join(f'/imsvc "{sdk / path}"' for path in includes)
        libpaths = " ".join(f'/libpath:"{sdk / path}"' for path in libdirs)
        librarian = shutil.which("llvm-lib")
        if not librarian:
            raise ValueError("llvm-lib is required on PATH")
        toolchain = ["-DCMAKE_SYSTEM_NAME=Windows", "-DCMAKE_SYSTEM_PROCESSOR=x86",
                     "-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_C_COMPILER_TARGET=i686-pc-windows-msvc",
                     f"-DCMAKE_AR={librarian}", "-DCMAKE_LINKER=lld-link", "-DCMAKE_RC_COMPILER=llvm-rc",
                     "-DCMAKE_MT=llvm-mt", f"-DCMAKE_EXE_LINKER_FLAGS={libpaths}"]

    release.prefix.mkdir(parents=True, exist_ok=True)
    source = prepare_source(archive, release)
    build = release.prefix / "cmake"
    subprocess.run(["cmake", "-S", source, "-B", build, "-G", "Ninja", *toolchain, f"-DCMAKE_C_FLAGS={cflags}",
                    "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_TRY_COMPILE_CONFIGURATION=Release",
                    "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded", f"-DCMAKE_INSTALL_PREFIX={release.prefix}",
                    "-DCMAKE_INSTALL_MESSAGE=NEVER", *options], check=True)
    subprocess.run(["cmake", "--build", build, "--target", target, "--parallel", str(jobs)], check=True)
    env = os.environ.copy()
    env.pop("DESTDIR", None)  # Install into the dependency's private prefix.
    subprocess.run(["cmake", "--install", build], env=env, check=True)


def build_curl(sdk, jobs, archive):
    """Return (include directory, static library). Consumers must define CURL_STATICLIB."""
    # HTTP/1.1 provides the upgrade for both ws:// and wss://.
    disabled = ("DICT FILE FTP GOPHER IMAP IPFS LDAP LDAPS MQTT POP3 RTSP SMTP TELNET TFTP "
                "ALTSVC AWS BASIC_AUTH BEARER_AUTH BINDLOCAL COOKIES DIGEST_AUTH DOH GETOPTIONS HEADERS_API "
                "HSTS HTTP_AUTH KERBEROS_AUTH MIME NEGOTIATE_AUTH NETRC PARSEDATE PROGRESS_METER PROXY SHA512_256 "
                "SHUFFLE_DNS").split()
    off = ("BUILD_SHARED_LIBS BUILD_CURL_EXE BUILD_TESTING BUILD_EXAMPLES BUILD_LIBCURL_DOCS BUILD_MISC_DOCS "
           "ENABLE_CURL_MANUAL ENABLE_UNIX_SOCKETS CURL_ZLIB CURL_BROTLI CURL_ZSTD CURL_USE_LIBPSL "
           "CURL_USE_LIBSSH2 CURL_USE_OPENSSL USE_LIBIDN2 USE_WIN32_IDN USE_NGHTTP2").split()
    options = ["-DCURL_STATIC_CRT=ON", "-DBUILD_STATIC_LIBS=ON", "-DCURL_USE_SCHANNEL=ON",
               "-DCURL_TARGET_WINDOWS_VERSION=0x0602", "-DCURL_DISABLE_WEBSOCKETS=OFF",
               "-DCMAKE_UNITY_BUILD=ON", "-DCURL_DROP_UNUSED=ON",
               *(f"-DCURL_DISABLE_{name}=ON" for name in disabled), *(f"-D{name}=OFF" for name in off)]
    build_static(CURL, "libcurl_static", options, sdk, jobs, archive)
    return CURL.prefix / "include", CURL.prefix / "lib/libcurl.lib"


def build_zlib(sdk, jobs, archive):
    options = ["-DZLIB_BUILD_STATIC=ON", "-DZLIB_BUILD_SHARED=OFF", "-DZLIB_BUILD_TESTING=OFF"]
    build_static(ZLIB, "zlibstatic", options, sdk, jobs, archive)
    return ZLIB.prefix / "include", ZLIB.prefix / "lib/libzs.lib"
