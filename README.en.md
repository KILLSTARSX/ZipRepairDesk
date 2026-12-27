# Disguised Archive Repairer · Zip Repair Desk

[简体中文](README.md)

Some downloads have a ZIP, RAR or 7Z archive tacked onto the end of an MP4 while keeping the `.mp4` extension. Your player plays it fine; your archive tool says it isn't an archive.

The reason is simple. The player only reads the MP4 boxes at the front, while the archive tool looks for an archive signature at the start of the file, and the two never meet. Zip Repair Desk follows the MP4 box structure to where the video really ends, cuts out the archive behind it and saves it as a file of its own. Since 2.4, a verified conversion removes the original file by default so only the extracted archive remains; turn the switch off in the main window or pass `--keep-source` to keep it.

![English interface](preview-en.png)

## Supported formats

| Format | What happens |
| --- | --- |
| ZIP / ZIP64 (including WinZip AES encryption) | Detected and extracted |
| 7Z | Structure checked, then extracted |
| RAR5 | Structure checked, then extracted |
| RAR4 | Detected only, not rewritten (there is no structural check for it) |
| CAB / ISO / GZIP / BZIP2 / XZ / ZSTD / TAR / ACE / ARJ / LZH | Detected only |
| MP4 / MKV / AVI / FLV / ASF / MPEG | Treated as video and reported as not an archive |

## What it does

- Drop in files or whole folders and process them as a batch in the background. You can cancel at any time.
- Output goes next to each source file, or into one folder you pick. Name clashes get a suffix; existing files are never overwritten.
- Keeps only the archive by default: after a verified conversion the original file (the video container included) is deleted. The switch in the main window turns this off.
- Optional: strip extra data left after the end of the archive.
- Light and dark themes, Chinese and English interfaces. The first launch follows your system settings.
- Multi-threaded batch processing with Low / Balanced / High presets that scale with the machine's logical processors (Low leaves headroom, Balanced uses half, High uses them all). A specific worker count can also be set from the command line.
- Chunked parallel copy for large files, buffered metadata parsing and a faster CRC-32. Output space is reserved up front and memory stays bounded by thread count and chunk size.
- Checks GitHub for a newer release on startup; the About dialog can check again on demand.
- Native Win32, written in C++17. One executable, about 400 KB, with no runtime to install.

## How to use

1. Run `ZipRepairDesk.exe`. No administrator rights needed.
2. Drop files or folders into the window, or click **Add files**.
3. Check that the items say **Ready**. **Delete the original on success** is on by default; turn it off if you want to keep the source files. Pick Low / Balanced / High under **Threads** if you want, then click **Start batch**.
4. When it's done, click **Open output**.

Plain videos, healthy ZIP files and detection-only formats show up as **Video**, **Nothing to do** or **Unsupported**. No extra copies are made for them. The original is deleted only when a new archive was actually produced and passed verification; untouched archives, plain videos, failed conversions and cancelled files are always kept.

### Security warning on launch

Check the **Publisher** field first. If it says **KILL-STAR SX**, the signature is working and the warning is not about the certificate; "Unknown publisher" means the root certificate still needs installing, as described in [certs/README.txt](certs/README.txt).

If the publisher is recognized and Windows still shows **Open File - Security Warning**, it is usually one of these two things:

- **The file carries the "came from the Internet" mark.** EXE files downloaded through a browser or a chat app get it. Right-click the file, open **Properties** and check **Unblock**, or run `Unblock-File .\ZipRepairDesk.exe` in PowerShell.
- **The file has a Low integrity label.** An EXE built or copied from a folder with that label is treated as untrusted even when it has no network mark and its signature is valid. Windows then warns on every launch and blocks registry writes from the program. `build.ps1` and `sign.ps1` now set their outputs to Medium integrity. To repair one file by hand:

```powershell
icacls .\dist\ZipRepairDesk.exe /setintegritylevel Medium
```

If the whole project tree is affected, run this once from the project root:

```powershell
icacls . /setintegritylevel "(OI)(CI)M" /T /C
```

## Building from source

You need a MinGW-w64 toolchain (`g++`, `windres`, `objcopy`); w64devkit works. Run this in PowerShell 5 or later:

```powershell
# Skip -Toolchain if the toolchain is on PATH or W64DEVKIT is set
.\build.ps1 -Toolchain C:\path\to\w64devkit
```

The output is `dist\ZipRepairDesk.exe`. Add `-WithCli` to build the command-line version as well.

The compiler flags are `-O2`, section garbage collection and static linking. The resource section is kept by an anchor symbol that `objcopy` adds; without it, `--gc-sections` would throw the section away.

## Threads and the command line

The window and the CLI share the same presets, scaled to the machine's logical processors:

| Preset | Allocation | Threads on a 64-logical-processor machine |
| --- | --- | --- |
| Low (`low`) | A quarter of the logical processors, at least 1 | 16 |
| Balanced (`balanced`, default) | Half of the logical processors, at least 1 | 32 |
| High (`high`) | All logical processors | 64 |

The worker count is capped at 64. With many files each worker handles one file; when there are fewer files than threads, spare workers help copy large files in chunks (up to 4 copy workers per file, chunks of 256 KB to 1 MB). More than 4 copy workers per file gave little extra throughput in testing, so High mainly helps when processing several files at once.

```powershell
ZipRepairDesk-CLI.exe convert --thread-mode low  --output out big.mp4
ZipRepairDesk-CLI.exe convert --thread-mode high --output out file1.mp4 file2.mp4
ZipRepairDesk-CLI.exe convert --threads 8 --output out big.mp4   # explicit 1-64
ZipRepairDesk-CLI.exe convert --keep-source --output out big.mp4 # keep the original
```

The CLI also removes the original after a successful conversion by default and keeps only the extracted archive; add `--keep-source` to keep the original.

The CLI defaults to Balanced; `--threads` takes precedence over `--thread-mode`. The chosen preset is stored in the user registry and reused on the next launch.

## Update check

The **Check updates** button at the top right of the main window and the one at the bottom of the About dialog both ask GitHub for the latest release. The app tries the GitHub API first and falls back to the public releases / tags Atom feeds when unauthenticated API requests are rate-limited. If the repository has not published any release or tag yet, the app says so instead of claiming to be the latest. The check runs on a background thread and does not block the window.

## Code signing and certificates

Release binaries are signed with the KILL-STAR SX code-signing certificate (SHA256). It is the same certificate setup as Jpg-Raw-Pair-Cleaner:

- Root: `certs\KILL-STAR SX Root CA.cer`. Install it for the current user under **Trusted Root Certification Authorities**.
- Leaf: CN=KILL-STAR SX, issued by that root. On a development machine it can also go under **Trusted Publishers**.
- One certificate pair signs every KILL-STAR SX program. The root only has to be installed once per user on each machine.

Installation steps are in [certs/README.txt](certs/README.txt). After rebuilding, sign the new binary with your local certificate:

```powershell
.\sign.ps1 -Thumbprint <certificate-thumbprint>
```

The script uses SHA256 and checks `Status -eq "Valid"`. Sign again after every rebuild. A signature says who published the file; it does not guarantee that SmartScreen or antivirus software will let it through.

## Tests

```powershell
python tests\run_tests.py         # ZIP / ZIP64, batches, trimming, unique names, CRC, source integrity
python tests\test_formats.py      # MP4+7Z, MP4+RAR5, RAR4 detection, video detection
python tests\gui_smoke.py         # Drive the real window through one conversion and verify CRC
python tests\capture_previews.py  # Recapture the Chinese and English previews
```

## License

[Apache License 2.0](LICENSE). Copyright © 2026 KILL-STAR SX.
