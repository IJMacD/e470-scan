# SANE backend PoC (`chmp`)

Builds `libsane-chmp` against `sane-backends` and `libchmp`. The backend name is
the **protocol** (CHMP), not a single PIXMA model — other recent Canon inkjets
that dropped BJNP likely speak the same HTTP command path.

## Build / install (Homebrew SANE on macOS)

```bash
make sane
# edit sane/chmp.conf and put your scanner IP there, then:
make install-sane   # copies libsane-chmp.1.so into brew's lib/sane + dll.conf
scanimage -L
scanimage -d chmp:192.0.2.10 --format=png > /tmp/scan.png
```

`192.0.2.10` is a documentation address — replace it with the scanner’s LAN IP.

Edit [`chmp.conf`](chmp.conf.in) / `/usr/local/etc/sane.d/chmp.conf`:

```
host 192.0.2.10
```

On macOS the backend is a **Mach-O bundle** named `libsane-chmp.1.so` (same
pattern as other Homebrew backends).

## Notes

- PoC: platen JPEG via CHMP, decoded to RGB/Gray for SANE.
- Device name form: `chmp:HOST`.
- `scanimage -L` fills the model from SNMPv1 (community `public`, then `canon_admin`) using Canon’s MDL OID, as ScanGear does.

## NAPS2 on macOS

NAPS2’s **SANE Driver** does **not** use Homebrew SANE. It loads a private
copy under `NAPS2.app/Contents/Resources/_mac/` (hardened runtime; unsigned
backends cannot be injected). So `scanimage -L` showing `chmp:…` does not
make the device appear in NAPS2.

For NAPS2, use the **ESCL Driver** against the eSCL gateway instead:

```bash
./build/e470-escl --host 192.0.2.10 --port 8080 -v
```

Then in NAPS2: New Profile → Choose device → **ESCL Driver** → Manual IP
`127.0.0.1`, port `8080`, HTTP.
