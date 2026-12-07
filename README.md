# e470-scan

Network scanning for Canon PIXMA E470 (and similar **CHMP-over-HTTP** models)
that do not speak BJNP. CHMP is Canon’s HTTP command protocol
(`/canon/ij/command2/port3`). This tree was developed against an E470.

## Models

Scanners that dropped BJNP and answer on `/canon/ij/command2/port3` are the
ones this driver can talk to. Only the E470 has been scanned with this tree.
The other names come from CHMP clients written for the G3010:

| Model | Basis |
|-------|--------|
| PIXMA E470 | Developed and scanned here |
| PIXMA G3010 | Working scans in [pixma-rs](https://github.com/pdrgds/pixma-rs) and [canon-g3010-chmp-scanner](https://github.com/wailun42/canon-g3010-chmp-scanner) |
| PIXMA G2010, G2020, G3020, G4010 | Same CHMP family, reported as likely by [pixma-rs](https://github.com/pdrgds/pixma-rs) |
| PIXMA G1010 and other G-series | Called out as likely by [canon-g3010-chmp-scanner](https://github.com/wailun42/canon-g3010-chmp-scanner) |

Those G3010 clients send `X-CHMP-Version: 1.4.0` and a slightly different
StartSession and ReadImage framing. This tree keeps the E470 request bytes
(`X-CHMP-Version: 1.0`). A `0x1515` reply means that unit rejected this
version or framing.

## Layout

| Path | Role |
|------|------|
| [`libchmp/`](libchmp/) | Shared C library (libcurl) — CHMP session + ScanParam3 |
| [`cli/`](cli/) | `e470-scan` command-line client |
| [`sane/`](sane/) | SANE backend PoC (`libsane-chmp`, device `chmp:HOST`) |
| [`escl/`](escl/) | eSCL/AirScan gateway PoC (tiny built-in HTTP server + Dockerfile) |
| [`ref/e470_scan.py`](ref/e470_scan.py) | Reference Python client (preview-crop, etc.) |

```text
CLI / SANE / eSCL  →  libchmp  →  scanner :80 /canon/ij/command2/port3
```

## Dependencies (macOS Homebrew)

```bash
brew install curl sane-backends jpeg-turbo pkg-config
```

## Build

```bash
make          # libchmp + cli + sane + escl
make cli      # ./build/e470-scan
make sane     # ./build/libsane-chmp.1.so
make escl     # ./build/e470-escl
```

## CLI

`--host` is required (no default IP).

```bash
./build/e470-scan --host 192.0.2.10
./build/e470-scan --host 192.0.2.10 --paper a4 --dpi 300 --out /tmp/scan.jpg
./build/e470-scan --host 192.0.2.10 --mm 210x297 --x 0 --y 0 -v
./build/e470-scan --host 192.0.2.10 --status
```

`192.0.2.10` is a documentation address — replace it with the scanner’s LAN IP.

`--status` queries `/canon/ij/command2/port1` (GetStatus), prints the print
state, the device response, and each interface (id, method, MAC), then exits.
It does not start a scan. `-v` logs the reply sizes.

Preview auto-crop remains on the Python reference:

```bash
python3 ref/e470_scan.py --host 192.0.2.10 --preview-crop
```

## SANE

See [`sane/README.md`](sane/README.md). Devices show up as `chmp:HOST`.

## eSCL (NAPS2 / AirScan)

NAPS2 on macOS cannot see Homebrew SANE backends — use this gateway with
NAPS2’s **ESCL Driver** (Manual IP `127.0.0.1`, port `8080`, HTTP).

```bash
./build/e470-escl --host 192.0.2.10 --port 8080 -v
curl -s http://127.0.0.1:8080/eSCL/ScannerCapabilities
```

Docker (from repo root):

```bash
docker build -f escl/Dockerfile -t e470-escl .
docker run --rm -p 8080:8080 -e PRINTER_HOST=192.0.2.10 e470-escl
```
