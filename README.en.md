# Disguised Archive Repairer · Zip Repair Desk

[简体中文](README.md)

Some downloads have a ZIP, RAR or 7Z archive tacked onto the end of an MP4 while keeping the `.mp4` extension. Your player plays it fine; your archive tool says it isn't an archive.

The reason is simple. The player only reads the MP4 boxes at the front, while the archive tool looks for an archive signature at the start of the file, and the two never meet. Zip Repair Desk follows the MP4 box structure to where the video really ends, cuts out the archive behind it and saves it as a file of its own. The source file is left untouched.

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
- Optional: strip extra data left after the end of the archive.
- Light and dark themes, Chinese and English interfaces. The first launch follows your system settings.
- Native Win32, written in C++17. One executable, about 235 KB, with no runtime to install.

## How to use

1. Run `ZipRepairDesk.exe`. No administrator rights needed.
2. Drop files or folders into the window, or click **Add files**.
3. Check that the items say **Ready**, then click **Start batch**.
4. When it's done, click **Open output**.

Plain videos, healthy ZIP files and detection-only formats show up as **Video**, **Nothing to do** or **Unsupported**. No extra copies are made for them.

### Security warning after downloading

An EXE downloaded through a browser or a chat app may carry the "came from the Internet" mark, and Windows will show an **Open File - Security Warning** once. This has nothing to do with UAC or administrator rights. The publisher should be **KILL-STAR SX**.

To remove the mark, right-click the file, open **Properties** and check **Unblock**, or run this in PowerShell:

```powershell
Unblock-File .\ZipRepairDesk.exe
```

Files built from source and files signed with `sign.ps1` on this machine have the mark cleared automatically.

## Building from source

You need a MinGW-w64 toolchain (`g++`, `windres`, `objcopy`); w64devkit works. Run this in PowerShell 5 or later:

```powershell
# Skip -Toolchain if the toolchain is on PATH or W64DEVKIT is set
.\build.ps1 -Toolchain C:\path\to\w64devkit
```

The output is `dist\ZipRepairDesk.exe`. Add `-WithCli` to build the command-line version as well.

The compiler flags are `-Oz`, section garbage collection and static linking. The resource section is kept by an anchor symbol that `objcopy` adds; without it, `--gc-sections` would throw the section away.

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
