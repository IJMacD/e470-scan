#!/usr/bin/env python3
"""
Scan from a Canon PIXMA E470 (and similar CHMP-only models) over the network.

Usage:
  python3 e470_scan.py --host 192.0.2.10
  python3 e470_scan.py --host 192.0.2.10 --preview-crop
  python3 e470_scan.py --host 192.0.2.10 --preview-crop --margin-mm 5
  python3 e470_scan.py --host 192.0.2.10 --paper auto
  python3 e470_scan.py --host 192.0.2.10 --mm 198x138 --x 5 --y 10
  python3 e470_scan.py --host 192.0.2.10 -v
"""

from __future__ import annotations

import argparse
import base64
import re
import socket
import struct
import sys
import time
import zlib
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

ENDPOINT = "/canon/ij/command2/port3"
CHMP_VERSION = "1.0"
VERBOSE = False

# Preview uses a fixed low-res raw scan of the full platen (from ScanGear capture).
PREVIEW_DPI = 75
PREVIEW_WIDTH = 640
PREVIEW_HEIGHT = 879  # ~8.53" × 11.72"

# Full platen size at 300 DPI (same extents as preview / Auto request window).
PLATEN_PX_300 = (2552, 3516)


EE20_PREVIEW_Z64 = (
    "eNoBGAjn9+4gAAAAAAAAAAAAAAAACAgQAAgEAAD2CgUPEBKWFMgWwBiMGjUcwx04H5og6yEtI2Ek"
    "iiWoJsEnzCjQKcwqwiuxLJstfi5dLzcwDTHeMasydDM6NPw0vjV6NjM36TecOE05+zmmOlA79zuc"
    "PD894D1+Phw/tz9TQOpAgUEVQqhCOkPKQ1hE5URxRfxFhUYNR5RHGkieSCRJpkknSqdKJkukSyJM"
    "nkwZTZNNDU6FTv1OdE/qT19Q1FBJUbxRLlKfUhBTgFPvU15UzFQ5VaVVEVZ9VudWUVe7VyVYjlj1"
    "WFxZw1kpWo5a81pYW7xbH1yCXOVcR12oXQlea17LXitfil/pX0dgpWACYV9hvGEYYnRiz2IqY4Vj"
    "32M6ZJNk7WRFZZ5l9mVNZqRm+2ZSZ6hn/mdUaKlo/mhTaadp/GlQaqNq9mpJa5tr7ms/bJFs4mwz"
    "bYRt1G0lbnRuxG4Vb2Rvs28BcFBwnnDrcDlxhnHTcSBybXK5cgVzUXOdc+lzNHR/dMp0FXVfdal1"
    "83U8doZ2z3YYd2F3qXfydzp4g3jKeBJ5WXmheed5Lnp1ert6AXtHe41703sYfF58o3zofC19cn22"
    "fft9P36CfsZ+Cn9Nf5B/038WgFmAm4DegCCBY4GlgeeBKIJqgquC7IItg26DroPvgy+EcISwhPCE"
    "L4VwhbCF74Uuhm2GrIbrhiqHaIenh+WHI4hhiJ+I3YgaiVmJlonTiRCKTYqKiseKA4tAi3yLuIv1"
    "izGMbIyojOSMH41cjZeN0o0NjkiOg469jviOM49tj6eP4Y8bkFWQj5DJkAORPZF2ka+R6JEiklqS"
    "k5LMkgWTPZN2k66T5pMelFaUj5THlP+UN5VulaaV3ZUUlkuWgpa5lvCWJ5del5SXy5cCmDiYb5il"
    "mNuYEZlHmX2ZspnomR2aU5qImr2a85oom16bkpvHm/ybMZxlnJqczpwDnTeda52fndOdB547nm+e"
    "op7XngqfPp9xn6Wf2J8LoD6gcaCkoNegCqE8oW+hoaHUoQeiOaJsop6i0KICozSjZqOYo8mj+6Mt"
    "pF6kkKTBpPOkJaVWpYeluKXppRqmS6Z7pqym3aYNpz6nbqefp8+n/6cwqGCokKjAqPCoIKlQqYCp"
    "sKnfqQ+qPqpuqp2qzKr8qiurW6uKq7mr6KsWrEWsdKyjrNGsAK0vrV2ti626reitFq5FrnOuoa7P"
    "rv2uK69Zr4evta/irxCwPbBrsJiwxrDzsCGxTrF7samx1rEDsjCyXbKJsray47IQszyzabOVs8Kz"
    "77MbtEi0dLSgtMy0+bQltVG1fbWptdW1ALYstli2hLavttu2B7cyt163ibe1t+C3C7g2uGK4jbi4"
    "uOO4Drk5uWO5j7m6ueS5D7o6umS6j7q5uuS6Drs5u2O7jbu4u+K7DLw3vGG8i7y1vN+8CL0yvVy9"
    "hr2wvdm9A74svla+f76pvtO+/L4mv0+/eL+hv8u/9L8dwEbAb8CYwMHA6cASwTvBZMGNwbbB3sEH"
    "wjDCWMKBwqnC0cL6wiLDSsNzw5vDw8PrwxTEPMRkxIzEtMTcxAPFK8VTxXvFosXKxfLFGcZBxmjG"
    "kca4xt/GB8cux1XHfcekx8vH8scZyEDIZ8iOyLXI3MgEySvJUsl4yZ/JxsntyRPKOspgyofKrcrU"
    "yvrKIctHy27LlMu7y+HLB8wtzFPMesygzMbM7MwSzTjNXs2DzanNz831zRvOQc5nzozOss7Yzv3O"
    "I89Iz27Pk8+4z97PA9Ao0E7Qc9CZ0L7Q49AI0S3RUtF30ZzRwdHm0QvSMNJV0nrSn9LE0ujSDdMy"
    "01bTe9Og08TT6dMN1DLUVtR61J/Uw9To1AzVMNVV1XnVndXB1eXVCdYt1lHWddaZ1r3W4dYF1ynX"
    "Tddx15XXudfc1wDYJNhH2GvYjtiy2NbY+dgc2UDZY9mH2avZztnx2RXaONpb2n7aodrE2ujaC9su"
    "21HbdNuX27rb3dsA3CPcRtxp3IvcrtzR3PTcFt053Vzdft2h3cTd590J3izeTt5x3pPetd7Y3vre"
    "HN8/32Hfg9+l38jf6t8M4C/gUeBz4JXgt+DZ4PvgHeE/4WHhg+Gk4cbh6OEK4iziTuJw4pHis+LV"
    "4vbiGOM541vjfOOe47/j4eMC5CTkReRn5IjkquTL5OzkDuUv5VDlceWS5bTl1eX25RfmOOZZ5nrm"
    "m+a85t3m/uYf50DnYeeC56Lnw+fk5wXoJuhG6GfoiOip6Mno6ugK6SvpTOls6Y3prenN6e7pDuov"
    "6k/qb+qQ6rHq0erx6hHrMutS63Lrkuuy69Lr8usS7DLsU+xz7JPss+zT7PPsE+0z7VPtcu2S7bLt"
    "0u3y7RHuMe5R7nDukO6w7tDu8O4P7y/vTu9u743vre/M7+zvC/Ar8ErwafCJ8KjwyPDn8AbxJvFF"
    "8WTxg/Gj8cLx4fEA8h/yPvJd8nzym/K78try+fIY8zfzVvN185PzsvPR8/DzD/Qu9Ez0a/SK9Kn0"
    "yPTn9AX1JPVC9WH1gPWe9b312/X69Rj2N/ZV9nT2k/ax9tD27vYM9yv3Sfdn94b3pPfC9+D3//cd"
    "+Dv4Wfh3+Jb4tPjS+PD4Dvks+Ur5afmH+aX5wvng+f75HPo6+lj6dvqU+rL60Pru+gz7KftH+2X7"
    "g/ug+7773Pv5+xf8NfxT/HD8jvyr/Mn85vwE/SH9P/1c/Xr9l/21/dL97/0N/iv+SP5l/oP+oP69"
    "/tr++P4V/zL/T/9s/4r/p//E/+H///8AAAArE1++Ww=="
)



def vlog(msg: str) -> None:
    if VERBOSE:
        print(msg, flush=True)


def status(msg: str, *, newline: bool = True) -> None:
    if newline:
        sys.stdout.write("\r\033[K")
        print(msg, flush=True)
    else:
        sys.stdout.write(f"\r\033[K{msg}")
        sys.stdout.flush()


def format_duration(seconds: float) -> str:
    seconds = max(0, int(seconds))
    m, s = divmod(seconds, 60)
    return f"{m}:{s:02d}"


def format_bytes(n: int) -> str:
    if n < 1024:
        return f"{n} B"
    if n < 1024 * 1024:
        return f"{n / 1024:.1f} KB"
    return f"{n / (1024 * 1024):.2f} MB"


def progress_bar(fraction: float, width: int = 28) -> str:
    fraction = 0.0 if fraction < 0 else 1.0 if fraction > 1 else fraction
    filled = int(round(width * fraction))
    return "[" + "#" * filled + "-" * (width - filled) + f"] {fraction * 100:5.1f}%"


def xml_mode_shift(job_id: str = " ") -> bytes:
    return (
        '<?xml version="1.0" encoding="utf-8" ?>'
        '<cmd xmlns:ivec="http://www.canon.com/ns/cmd/2008/07/common/" '
        'xmlns:vcn="http://www.canon.com/ns/cmd/2008/07/canon/">'
        "<ivec:contents>"
        "<ivec:operation>VendorCmd</ivec:operation>"
        '<ivec:param_set servicetype="scan">'
        f"<ivec:jobID>{job_id}</ivec:jobID>"
        "<vcn:ijoperation>ModeShift</vcn:ijoperation>"
        "<vcn:ijmode>1</vcn:ijmode>"
        "</ivec:param_set>"
        "</ivec:contents>"
        "</cmd>"
    ).encode("utf-8")


def xml_start_job(job_id: str = "00000001") -> bytes:
    return (
        '<?xml version="1.0" encoding="utf-8" ?>'
        '<cmd xmlns:ivec="http://www.canon.com/ns/cmd/2008/07/common/">'
        "<ivec:contents>"
        "<ivec:operation>StartJob</ivec:operation>"
        '<ivec:param_set servicetype="scan">'
        f"<ivec:jobID>{job_id}</ivec:jobID>"
        "<ivec:bidi>1</ivec:bidi>"
        "</ivec:param_set>"
        "</ivec:contents>"
        "</cmd>"
    ).encode("utf-8")


def xml_end_job(job_id: str = "00000001") -> bytes:
    return (
        '<?xml version="1.0" encoding="utf-8" ?>'
        '<cmd xmlns:ivec="http://www.canon.com/ns/cmd/2008/07/common/">'
        "<ivec:contents>"
        "<ivec:operation>EndJob</ivec:operation>"
        '<ivec:param_set servicetype="scan">'
        f"<ivec:jobID>{job_id}</ivec:jobID>"
        "</ivec:param_set>"
        "</ivec:contents>"
        "</cmd>"
    ).encode("utf-8")


def recv_until(sock: socket.socket, marker: bytes) -> bytes:
    data = bytearray()
    while marker not in data:
        chunk = sock.recv(1)
        if not chunk:
            raise EOFError("socket closed while reading headers")
        data.extend(chunk)
    return bytes(data)


def parse_headers(header_bytes: bytes) -> tuple[str, dict[str, str]]:
    text = header_bytes.decode("iso-8859-1", "replace")
    lines = text.split("\r\n")
    status_line = lines[0]
    headers: dict[str, str] = {}
    for line in lines[1:]:
        if ":" in line:
            key, value = line.split(":", 1)
            headers[key.strip().lower()] = value.strip()
    return status_line, headers


def read_chunked(sock: socket.socket) -> bytes:
    body = bytearray()
    while True:
        line = bytearray()
        while not line.endswith(b"\r\n"):
            byte = sock.recv(1)
            if not byte:
                raise EOFError("socket closed while reading chunk size")
            line.extend(byte)
        size_text = line.strip().split(b";", 1)[0]
        if not size_text:
            continue
        size = int(size_text, 16)
        if size == 0:
            while True:
                rest = sock.recv(1)
                if not rest or rest == b"\n":
                    break
            break
        chunk = bytearray()
        while len(chunk) < size:
            part = sock.recv(size - len(chunk))
            if not part:
                raise EOFError("socket closed while reading chunk body")
            chunk.extend(part)
        body.extend(chunk)
        trailer = sock.recv(2)
        if trailer != b"\r\n":
            raise ValueError(f"bad chunk trailer: {trailer!r}")
    return bytes(body)


def read_response(sock: socket.socket) -> tuple[str, dict[str, str], bytes]:
    head = recv_until(sock, b"\r\n\r\n")
    status_line, headers = parse_headers(head)
    if "200" not in status_line:
        body = b""
        if "content-length" in headers:
            n = int(headers["content-length"])
            while len(body) < n:
                body += sock.recv(n - len(body))
        raise RuntimeError(f"HTTP failed: {status_line}; body={body[:300]!r}")

    if "chunked" in headers.get("transfer-encoding", "").lower():
        body = read_chunked(sock)
    else:
        n = int(headers.get("content-length", "0"))
        body = bytearray()
        while len(body) < n:
            part = sock.recv(n - len(body))
            if not part:
                raise EOFError("socket closed while reading body")
            body.extend(part)
        body = bytes(body)
    return status_line, headers, body


class Chmp:
    def __init__(self, host: str, timeout: float) -> None:
        self.host = host
        self.sock = socket.create_connection((host, 80), timeout=timeout)
        self.sock.settimeout(timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def post(self, body: bytes) -> tuple[str, dict[str, str], bytes]:
        req = (
            f"POST {ENDPOINT} HTTP/1.1\r\n"
            f"Host: {self.host}\r\n"
            "Connection: Keep-Alive\r\n"
            "Content-Type: application/octet-stream\r\n"
            f"Content-Length: {len(body)}\r\n"
            f"X-CHMP-Version: {CHMP_VERSION}\r\n"
            "\r\n"
        ).encode("ascii") + body
        self.sock.sendall(req)
        return read_response(self.sock)

    def get(self) -> tuple[str, dict[str, str], bytes]:
        req = (
            f"GET {ENDPOINT} HTTP/1.1\r\n"
            f"Host: {self.host}\r\n"
            "Connection: Keep-Alive\r\n"
            f"X-CHMP-Version: {CHMP_VERSION}\r\n"
            "\r\n"
        ).encode("ascii")
        self.sock.sendall(req)
        return read_response(self.sock)

    def exchange(self, body: bytes, label: str) -> bytes:
        self.post(body)
        _status, _headers, resp = self.get()
        preview = resp[:24].hex() if resp else ""
        vlog(f"{label}: {len(resp)} bytes {preview}")
        return resp


def checksum_params(params: bytes) -> bytes:
    if not params:
        return params
    buf = bytearray(params)
    buf[-1] = (-sum(buf[:-1])) & 0xFF
    return bytes(buf)


def build_command(code: int, flags: int = 0, params: bytes = b"", tail: int | None = None) -> bytes:
    params = checksum_params(params) if params else params
    header = bytearray(16)
    struct.pack_into(">HH", header, 0, code, flags)
    value = len(params) if tail is None else tail
    struct.pack_into(">H", header, 14, value)
    return bytes(header) + params


def cmd_capability() -> bytes:
    return bytes.fromhex("f3200000000000000000000000000010")


def cmd_start_session(flags: int = 0) -> bytes:
    return build_command(0xDB20, flags=flags)


def cmd_wait_status() -> bytes:
    return bytes.fromhex("ed200000000000000000000000000008")


def cmd_status3() -> bytes:
    return bytes.fromhex("da200000000000000000000000000008")


def cmd_get_dimensions() -> bytes:
    return bytes.fromhex("dc200000000000000000000000000008")


def cmd_read_image() -> bytes:
    return bytes.fromhex("d4200000000000000000000000100008")


def cmd_finish() -> bytes:
    return bytes.fromhex("e1200000000000000000000000000100")


def cmd_abort_session() -> bytes:
    return bytes.fromhex("ef200000000000000000000000000000")


def cmd_scan_start() -> bytes:
    return bytes.fromhex("d9200001000000000000000000000000")


def load_ee20_preview() -> bytes:
    sibling = Path(__file__).with_name("ee20_preview.bin")
    if sibling.is_file():
        data = sibling.read_bytes()
        if len(data) == 2072 and data[:2] == b"\xee\x20":
            return data
    return zlib.decompress(base64.b64decode(EE20_PREVIEW_Z64))


WINDOWS_A4_SCANPARAM3_300 = bytes.fromhex(
    "d8200000000000000000000000000038"
    "0101010000000000812c812c0000000000000000000009b000000db3"
    "08180001ff82000201003138303600000000000003000000000000b3"
)
WINDOWS_AUTO_SCANPARAM3_300 = bytes.fromhex(
    "d8200000000000000000000000000038"
    "0101010000000000812c812c0000000000000000000009f800000dbc"
    "08180002ff820002010031383036030000000000030000000000005e"
)
WINDOWS_PREVIEW_SCANPARAM3_75 = bytes.fromhex(
    "d8200000000000000000000000000038"
    "0101010000000000804b804b0000000000000000000002800000036f"
    "08180000ff81000201003138303700000000000001000000000000ff"
)

PAPER_PX_300 = {
    "a4": (2480, 3507),
    "a4-landscape": (3507, 2480),
    "letter": (2550, 3300),
    "letter-landscape": (3300, 2550),
    "auto": (2552, 3516),
}


@dataclass(frozen=True)
class Region:
    width: int
    height: int
    x: int = 0
    y: int = 0
    auto: bool = False
    label: str = "custom"


def parse_wxh(value: str, kind: str) -> tuple[float, float]:
    m = re.fullmatch(r"\s*([0-9]*\.?[0-9]+)\s*[x×,]\s*([0-9]*\.?[0-9]+)\s*", value, re.I)
    if not m:
        raise argparse.ArgumentTypeError(
            f"invalid {kind} size {value!r}; expected WIDTHxHEIGHT (e.g. 210x297)"
        )
    w, h = float(m.group(1)), float(m.group(2))
    if w <= 0 or h <= 0:
        raise argparse.ArgumentTypeError(f"{kind} dimensions must be positive")
    return w, h


def mm_to_px(mm: float, dpi: int) -> int:
    return int(mm / 25.4 * dpi)


def resolve_region(
    *,
    dpi: int,
    paper: str,
    mm: str | None,
    px: str | None,
    x_mm: float | None,
    y_mm: float | None,
    x_px: int | None,
    y_px: int | None,
) -> Region:
    if mm is not None and px is not None:
        raise ValueError("use only one of --mm or --px")

    if mm is not None:
        w_mm, h_mm = parse_wxh(mm, "mm")
        width, height = mm_to_px(w_mm, dpi), mm_to_px(h_mm, dpi)
        label = f"{w_mm:g}x{h_mm:g}mm"
        auto = False
    elif px is not None:
        w_px, h_px = parse_wxh(px, "px")
        width, height = int(round(w_px)), int(round(h_px))
        label = f"{width}x{height}px"
        auto = False
    else:
        if paper not in PAPER_PX_300:
            raise ValueError(f"unknown paper: {paper}")
        w300, h300 = PAPER_PX_300[paper]
        width = int(round(w300 * dpi / 300))
        height = int(round(h300 * dpi / 300))
        label = paper
        auto = paper == "auto"

    if x_mm is not None and x_px is not None:
        raise ValueError("use only one of --x and --x-px")
    if y_mm is not None and y_px is not None:
        raise ValueError("use only one of --y and --y-px")

    x = mm_to_px(x_mm, dpi) if x_mm is not None else (x_px or 0)
    y = mm_to_px(y_mm, dpi) if y_mm is not None else (y_px or 0)

    if auto and (x or y):
        raise ValueError("offsets cannot be used with --paper auto")
    if x < 0 or y < 0:
        raise ValueError("offsets must be >= 0")
    if width < 1 or height < 1:
        raise ValueError("scan region too small")

    return Region(width=width, height=height, x=x, y=y, auto=auto, label=label)


def build_scan_params(dpi: int, region: Region, gray: bool = False) -> bytes:
    if (
        dpi == 300
        and not gray
        and region.x == 0
        and region.y == 0
        and region.width == 2480
        and region.height == 3507
        and not region.auto
    ):
        return WINDOWS_A4_SCANPARAM3_300
    if (
        dpi == 300
        and not gray
        and region.x == 0
        and region.y == 0
        and region.width == 2552
        and region.height == 3516
        and region.auto
    ):
        return WINDOWS_AUTO_SCANPARAM3_300

    data = bytearray(0x38)
    data[0x00] = 0x01
    data[0x01] = 0x01
    data[0x02] = 0x01
    data[0x08:0x0A] = struct.pack(">H", dpi | 0x8000)
    data[0x0A:0x0C] = struct.pack(">H", dpi | 0x8000)
    data[0x0C:0x10] = struct.pack(">I", region.x)
    data[0x10:0x14] = struct.pack(">I", region.y)
    data[0x14:0x18] = struct.pack(">I", region.width)
    data[0x18:0x1C] = struct.pack(">I", region.height)
    if gray:
        data[0x1C] = 0x04
        data[0x1D] = 8
    else:
        data[0x1C] = 0x08
        data[0x1D] = 24
    data[0x1F] = 0x02 if region.auto else 0x01
    data[0x20] = 0xFF
    data[0x21] = 0x82  # JPEG
    data[0x23] = 0x02
    data[0x24] = 0x01
    data[0x26:0x2A] = b"1806"
    data[0x2A] = 0x03 if region.auto else 0x00
    data[0x30] = 0x03
    return build_command(0xD820, params=bytes(data))


def build_preview_params() -> bytes:
    return WINDOWS_PREVIEW_SCANPARAM3_75


def default_output_path(out_arg: str | None, name: str | None = None) -> Path:
    """Use a .jpg/--jpeg --out path unchanged. Otherwise write prefix_stamp.jpg.

    --name replaces the default prefix ("scan") of that generated file.
    """
    prefix = name or "scan"
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    filename = f"{prefix}_{stamp}.jpg"
    if not out_arg:
        return Path(filename)
    path = Path(out_arg).expanduser()
    if path.suffix.lower() in {".jpg", ".jpeg"}:
        if name:
            raise ValueError(
                "--name applies to a generated filename; --out already names a JPEG"
            )
        return path
    return path / filename


def status_code(resp: bytes) -> int | None:
    if len(resp) < 2:
        return None
    return struct.unpack(">H", resp[:2])[0]


WORD_OK = 0x0606
WORD_BUSY = 0x1414
WORD_NAK = 0x1515
NAK_REASON = (
    "scanner does not implement this CHMP version or command framing"
)


def progress_name(progress: int) -> str:
    return {
        0x00: "idle",
        0x01: "preparing",
        0x02: "scanning",
        0x03: "ready",
    }.get(progress, "in progress")


def short_checksum_ok(resp: bytes) -> bool | None:
    """True/False for 16- and 24-byte replies; None when the check does not apply."""
    if len(resp) not in (16, 24):
        return None
    return (sum(resp) & 0xFF) == 0x0C


def log_checksum(resp: bytes, label: str) -> None:
    if short_checksum_ok(resp) is False:
        vlog(f"  {label}: checksum 0x{sum(resp) & 0xFF:02x}, expected 0x0c")


def log_capability(resp: bytes, label: str) -> None:
    log_checksum(resp, label)
    if len(resp) > 18:
        vlog(f"  {label}: byte[18]=0x{resp[18]:02x}")
    else:
        vlog(f"  {label}: short capability ({len(resp)} bytes)")


def dimension_lines(resp: bytes) -> int | None:
    if len(resp) < 12:
        return None
    return struct.unpack(">H", resp[10:12])[0]


def scanparam_height(params: bytes) -> int | None:
    off = 16 + 0x18
    if len(params) < off + 4:
        return None
    return struct.unpack(">I", params[off : off + 4])[0]


def require_ok(resp: bytes, label: str) -> None:
    code = status_code(resp)
    if code == WORD_OK:
        return
    if code is None:
        raise RuntimeError(f"{label}: short response")
    if code == WORD_NAK:
        raise RuntimeError(f"{label} rejected (0x1515): {NAK_REASON}")
    if code == WORD_BUSY:
        raise RuntimeError(f"{label} busy (0x1414)")
    raise RuntimeError(f"{label} failed: code={code!r} resp={resp.hex()}")


def parse_image_block(resp: bytes) -> tuple[bool, bytes]:
    require_ok(resp, "ReadImage")
    if len(resp) < 16:
        raise RuntimeError(f"short image response: {resp.hex()}")
    end = (resp[8] & 0x20) != 0
    data_len = struct.unpack(">I", resp[12:16])[0]
    data = resp[16 : 16 + data_len]
    if data_len and len(data) != data_len:
        data = resp[16:]
    return end, data


def xml_ok(resp: bytes, label: str) -> None:
    if b"OK" not in resp:
        raise RuntimeError(f"{label} rejected: {resp[:400]!r}")


def estimate_jpeg_size(region: Region, gray: bool) -> int:
    bpp = 0.35 if gray else 0.7
    return max(64_000, int(region.width * region.height * bpp))


def run_scan_job(
    host: str,
    timeout: float,
    *,
    params: bytes,
    expected_bytes: int,
    raw: bool,
    session_flags: int,
    send_ee20: bool,
    poll_ed20: bool,
    progress_label: str,
) -> bytes:
    """Run one CHMP scan session; return JPEG or raw RGB bytes."""
    conn = Chmp(host, timeout)
    image = bytearray()
    try:
        xml_ok(conn.exchange(xml_mode_shift(" "), "ModeShift blank"), "ModeShift blank")
        log_capability(conn.exchange(cmd_capability(), "Capability pre"), "Capability pre")
        xml_ok(conn.exchange(xml_start_job(), "StartJob"), "StartJob")
        xml_ok(conn.exchange(xml_mode_shift("00000001"), "ModeShift job"), "ModeShift job")
        require_ok(conn.exchange(cmd_start_session(session_flags), "StartSession"), "StartSession")
        log_capability(
            conn.exchange(cmd_capability(), "Capability session"), "Capability session"
        )

        if send_ee20:
            ee20 = load_ee20_preview()
            for i in range(3):
                require_ok(conn.exchange(ee20, f"EE20 {i}"), f"EE20 {i}")

        require_ok(conn.exchange(params, "ScanParam3"), "ScanParam3")
        require_ok(conn.exchange(cmd_scan_start(), "ScanStart3"), "ScanStart3")

        if poll_ed20:
            for i in range(8):
                conn.exchange(cmd_wait_status(), f"WaitStatus {i}")
                time.sleep(0.2)

        deadline = time.time() + 180
        scan_started = time.time()
        while True:
            resp = conn.exchange(cmd_status3(), "Status3")
            log_checksum(resp, "Status3")
            code = status_code(resp)
            if not VERBOSE:
                status(
                    f"{progress_label}… {format_duration(time.time() - scan_started)}",
                    newline=False,
                )
            if code == WORD_BUSY:
                vlog("  Status3 busy")
                if time.time() > deadline:
                    raise TimeoutError("timed out waiting for scan data")
                time.sleep(0.35)
                continue
            require_ok(resp, "Status3")
            if len(resp) > 8:
                ready = resp[8]
                vlog(f"  status byte[8]=0x{ready:02x} ({progress_name(ready)})")
            else:
                ready = None
                vlog(f"  status short ({len(resp)} bytes)")
            if ready == 0x03:
                break
            if time.time() > deadline:
                raise TimeoutError("timed out waiting for scan data")
            time.sleep(0.35)

        dim = conn.exchange(cmd_get_dimensions(), "GetDimensions")
        log_checksum(dim, "GetDimensions")
        lines = dimension_lines(dim)
        if lines is None:
            vlog(f"  GetDimensions: short reply ({len(dim)} bytes)")
        else:
            vlog(
                f"  GetDimensions: lines={lines} "
                f"requested height={scanparam_height(params)}"
            )

        empty_streak = 0
        recv_started = time.time()
        for i in range(5000):
            resp = conn.exchange(cmd_read_image(), f"ReadImage {i:03d}")
            if status_code(resp) == WORD_BUSY:
                vlog("  ReadImage busy")
                time.sleep(0.05)
                continue
            if (
                not raw
                and len(resp) >= 16
                and resp[8] == 0x01
                and b"\xff\xd8" not in resp[:64]
                and len(resp) < 512
                and len(image) > 0
            ):
                vlog(f"  trailing status block ({len(resp)} bytes), stopping")
                break
            end, data = parse_image_block(resp)
            if data:
                image.extend(data)
                empty_streak = 0
                vlog(f"  chunk={len(data)} total={len(image)} end={end}")
            else:
                empty_streak += 1
                time.sleep(0.05)
            if not VERBOSE:
                frac = min(0.99, len(image) / expected_bytes) if expected_bytes else 0.0
                status(
                    f"Receiving… {progress_bar(frac)}  {format_bytes(len(image))}  "
                    f"{format_duration(time.time() - recv_started)}",
                    newline=False,
                )
            if end:
                break
        else:
            raise RuntimeError("ReadImage loop hit limit without end flag")

        if not VERBOSE:
            status(
                f"Receiving… {progress_bar(1.0)}  {format_bytes(len(image))}",
                newline=False,
            )
            sys.stdout.write("\n")

        if raw:
            expected = PREVIEW_WIDTH * PREVIEW_HEIGHT * 3
            if len(image) < expected:
                raise RuntimeError(
                    f"raw preview short: got {len(image)} expected {expected}"
                )
            if len(image) > expected:
                # Keep exact frame; ignore rare trailing padding.
                image = image[:expected]
        else:
            if not image.startswith(b"\xff\xd8"):
                raise RuntimeError(f"output is not JPEG (starts with {image[:16].hex()})")

        # Cleanup before returning so next session can start cleanly.
        try:
            if not raw:
                conn.exchange(cmd_finish(), "Finish")
            abort = conn.exchange(cmd_abort_session(), "AbortSession")
            log_checksum(abort, "AbortSession")
            if len(abort) > 8:
                closed = " (session closed)" if abort[8] == 0x28 else ""
                vlog(f"  AbortSession byte[8]=0x{abort[8]:02x}{closed}")
            conn.exchange(xml_end_job(), "EndJob")
        except Exception as exc:  # noqa: BLE001
            vlog(f"cleanup warning: {exc}")
        return bytes(image)
    finally:
        conn.close()


def find_content_bbox(
    rgb: bytes,
    width: int,
    height: int,
    *,
    threshold: int | None = None,
    sample_step: int = 1,
) -> tuple[int, int, int, int]:
    """Return inclusive (x0, y0, x1, y1) of document content.

    Uses average brightness with an adaptive threshold, then keeps only rows
    and columns that have a meaningful density of dark pixels so scanner
    noise in empty platen areas does not expand the crop.
    """
    if len(rgb) != width * height * 3:
        raise ValueError(f"raw size mismatch: {len(rgb)} != {width*height*3}")

    samples: list[float] = []
    for y in range(0, height, 4):
        row = y * width * 3
        for x in range(0, width, 4):
            i = row + x * 3
            samples.append((rgb[i] + rgb[i + 1] + rgb[i + 2]) / 3.0)
    samples.sort()
    if not samples:
        raise RuntimeError("empty preview")

    if threshold is None:
        bg = samples[int(len(samples) * 0.90)]
        thr = max(180.0, bg - 30.0)
    else:
        thr = float(threshold)

    # Boolean mask of dark pixels (sampled).
    mask = [[False] * width for _ in range(height)]
    for y in range(0, height, sample_step):
        row = y * width * 3
        for x in range(0, width, sample_step):
            i = row + x * 3
            avg = (rgb[i] + rgb[i + 1] + rgb[i + 2]) / 3.0
            if avg < thr:
                mask[y][x] = True

    row_frac = []
    for y in range(height):
        cols = range(0, width, sample_step)
        n = max(1, len(list(cols)))
        dark = sum(1 for x in range(0, width, sample_step) if mask[y][x])
        row_frac.append(dark / n)

    # Rows that look like they contain document ink/graphics.
    row_min = 0.02
    content_rows = [y for y, f in enumerate(row_frac) if f >= row_min]
    if not content_rows:
        raise RuntimeError(
            f"no content detected in preview (threshold={thr:.0f}; try --threshold)"
        )

    y0, y1 = content_rows[0], content_rows[-1]

    col_dark = [0] * width
    col_n = [0] * width
    for y in content_rows:
        for x in range(0, width, sample_step):
            col_n[x] += 1
            if mask[y][x]:
                col_dark[x] += 1
    col_min = 0.02
    content_cols = [
        x for x in range(0, width, sample_step)
        if col_n[x] and (col_dark[x] / col_n[x]) >= col_min
    ]
    if not content_cols:
        raise RuntimeError("no content columns detected in preview")
    x0, x1 = content_cols[0], content_cols[-1]
    return x0, y0, x1, y1



def bbox_to_region(
    bbox: tuple[int, int, int, int],
    *,
    preview_dpi: int,
    final_dpi: int,
    margin_mm: float,
    platen_w: int,
    platen_h: int,
) -> Region:
    x0, y0, x1, y1 = bbox
    scale = final_dpi / preview_dpi
    margin = mm_to_px(margin_mm, final_dpi)

    x = max(0, int(x0 * scale) - margin)
    y = max(0, int(y0 * scale) - margin)
    x2 = min(platen_w, int((x1 + 1) * scale) + margin)
    y2 = min(platen_h, int((y1 + 1) * scale) + margin)
    width = max(1, x2 - x)
    height = max(1, y2 - y)
    return Region(
        width=width,
        height=height,
        x=x,
        y=y,
        auto=False,
        label=f"crop {width}x{height}+{x}+{y}",
    )


def save_preview_jpeg(rgb: bytes, width: int, height: int, path: Path) -> None:
    try:
        from PIL import Image
    except ImportError as exc:
        raise RuntimeError(
            "Pillow is required for --save-preview (pip install pillow)"
        ) from exc
    img = Image.frombytes("RGB", (width, height), rgb)
    path.parent.mkdir(parents=True, exist_ok=True)
    img.save(path, format="JPEG", quality=85)


def scan(
    host: str,
    out: Path,
    dpi: int,
    gray: bool,
    region: Region,
    timeout: float,
) -> None:
    status(f"Connecting to {host}…")
    t0 = time.time()
    origin = f" @ ({region.x},{region.y})" if region.x or region.y else ""
    status(
        f"Scanning {region.label} @ {dpi} DPI "
        f"({region.width}×{region.height} px{origin})…"
    )
    params = build_scan_params(dpi, region=region, gray=gray)
    image = run_scan_job(
        host,
        timeout,
        params=params,
        expected_bytes=estimate_jpeg_size(region, gray),
        raw=False,
        session_flags=0,
        send_ee20=False,
        poll_ed20=region.auto,
        progress_label="Scanning",
    )
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(image)
    status(f"Saved {format_bytes(len(image))} → {out}  ({format_duration(time.time() - t0)})")


def scan_preview_crop(
    host: str,
    out: Path,
    dpi: int,
    gray: bool,
    timeout: float,
    margin_mm: float,
    threshold: int | None,
    save_preview: Path | None,
) -> None:
    status(f"Connecting to {host}…")
    t0 = time.time()

    status(
        f"Preview @ {PREVIEW_DPI} DPI "
        f"({PREVIEW_WIDTH}×{PREVIEW_HEIGHT} raw)…"
    )
    raw = run_scan_job(
        host,
        timeout,
        params=build_preview_params(),
        expected_bytes=PREVIEW_WIDTH * PREVIEW_HEIGHT * 3,
        raw=True,
        session_flags=1,
        send_ee20=True,
        poll_ed20=False,
        progress_label="Preview",
    )

    if save_preview is not None:
        save_preview_jpeg(raw, PREVIEW_WIDTH, PREVIEW_HEIGHT, save_preview)
        status(f"Saved preview → {save_preview}")

    bbox = find_content_bbox(raw, PREVIEW_WIDTH, PREVIEW_HEIGHT, threshold=threshold)
    vlog(f"preview bbox={bbox}")
    platen_w = int(round(PLATEN_PX_300[0] * dpi / 300))
    platen_h = int(round(PLATEN_PX_300[1] * dpi / 300))
    region = bbox_to_region(
        bbox,
        preview_dpi=PREVIEW_DPI,
        final_dpi=dpi,
        margin_mm=margin_mm,
        platen_w=platen_w,
        platen_h=platen_h,
    )
    status(
        f"Detected crop {region.width}×{region.height} px "
        f"at ({region.x},{region.y}) with {margin_mm:g} mm margin"
    )

    # Brief pause so the printer releases the previous job cleanly.
    time.sleep(0.8)
    status(
        f"Final scan @ {dpi} DPI "
        f"({region.width}×{region.height} px @ ({region.x},{region.y}))…"
    )
    params = build_scan_params(dpi, region=region, gray=gray)
    image = run_scan_job(
        host,
        timeout,
        params=params,
        expected_bytes=estimate_jpeg_size(region, gray),
        raw=False,
        session_flags=0,
        send_ee20=False,
        poll_ed20=False,
        progress_label="Scanning",
    )
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(image)
    status(f"Saved {format_bytes(len(image))} → {out}  ({format_duration(time.time() - t0)})")


def main() -> int:
    global VERBOSE

    parser = argparse.ArgumentParser(description="Scan from Canon E470 via CHMP/HTTP")
    parser.add_argument("--host", required=True, help="scanner IP")
    parser.add_argument(
        "--out",
        default=None,
        help="JPEG file as given, or a directory for a dated file",
    )
    parser.add_argument(
        "--name",
        default=None,
        help="prefix of a dated file when --out is omitted or is a directory (default: scan)",
    )
    parser.add_argument("--dpi", type=int, default=300, choices=(75, 150, 300, 600))
    parser.add_argument("--gray", action="store_true", help="grayscale instead of color")
    parser.add_argument(
        "--paper",
        choices=tuple(PAPER_PX_300),
        default="a4",
        help="preset size (ignored if --mm/--px/--preview-crop)",
    )
    parser.add_argument("--mm", metavar="WxH", help="custom size in mm, e.g. 210x297")
    parser.add_argument("--px", metavar="WxH", help="custom size in pixels at --dpi")
    parser.add_argument("--x", type=float, default=None, metavar="MM", help="left offset mm")
    parser.add_argument("--y", type=float, default=None, metavar="MM", help="top offset mm")
    parser.add_argument("--x-px", type=int, default=None, metavar="PX", help="left offset px")
    parser.add_argument("--y-px", type=int, default=None, metavar="PX", help="top offset px")
    parser.add_argument(
        "--preview-crop",
        action="store_true",
        help="low-res raw preview, detect content, then final JPEG crop",
    )
    parser.add_argument(
        "--margin-mm",
        type=float,
        default=0.0,
        help="margin around detected content for --preview-crop (default 0)",
    )
    parser.add_argument(
        "--threshold",
        type=int,
        default=None,
        help="content brightness threshold 0-255 (default: adaptive from preview)",
    )
    parser.add_argument(
        "--save-preview",
        nargs="?",
        const="AUTO",
        default=None,
        help="save preview JPEG (optional path; default dated preview_*.jpg)",
    )
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("-v", "--verbose", action="store_true", help="protocol trace")
    args = parser.parse_args()
    VERBOSE = args.verbose

    if args.name and ("/" in args.name or "\\" in args.name):
        print("ERROR: --name must be a filename prefix", file=sys.stderr)
        return 2
    try:
        out = default_output_path(args.out, args.name)
    except ValueError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    try:
        if args.preview_crop:
            if args.mm or args.px or args.x is not None or args.y is not None or args.x_px or args.y_px:
                raise ValueError("--preview-crop cannot be combined with --mm/--px/--x/--y")
            preview_path = None
            if args.save_preview is not None:
                if args.save_preview == "AUTO":
                    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
                    preview_path = out.with_name(f"preview_{stamp}.jpg")
                else:
                    preview_path = Path(args.save_preview).expanduser()
            scan_preview_crop(
                host=args.host,
                out=out,
                dpi=args.dpi,
                gray=args.gray,
                timeout=args.timeout,
                margin_mm=args.margin_mm,
                threshold=args.threshold,
                save_preview=preview_path,
            )
        else:
            region = resolve_region(
                dpi=args.dpi,
                paper=args.paper,
                mm=args.mm,
                px=args.px,
                x_mm=args.x,
                y_mm=args.y,
                x_px=args.x_px,
                y_px=args.y_px,
            )
            scan(
                host=args.host,
                out=out,
                dpi=args.dpi,
                gray=args.gray,
                region=region,
                timeout=args.timeout,
            )
    except Exception as exc:  # noqa: BLE001
        if not VERBOSE:
            sys.stdout.write("\n")
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
