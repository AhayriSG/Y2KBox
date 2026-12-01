# T20a — CD Copy-Protection Reverse-Engineering & Optical-Drive Diagnostic Guide

This runbook helps Windows XP testers collect reproducible evidence when a copy-protected CD title fails in Y2KBox's emulated CD/DVD (ATAPI) drive. The initial investigation target is **SafeDisc through version 2.8**. SafeDisc 2.9 and newer are more complex and are deferred from this initial scope.

If you do not want to use Daemon Tools 3.47 inside the XP guest, these steps let you send useful evidence to a coding agent so the issue can be investigated and, where justified, fixed in Y2KBox's CDVD emulation itself. Daemon Tools is an optional reference/workaround, not a requirement.

Collect all artifacts from the **same image and same reproduction session**. Do not upload copyrighted disc contents; provide metadata, command outputs, logs, and only small diagnostic excerpts.

## 1. Verify the host CUE/BIN image

Before booting XP, record the complete `.cue` sheet text. Include every `FILE`, `TRACK`, `FLAGS`, `PREGAP`, `POSTGAP`, and `INDEX` line. Note whether the image is single-BIN or split-BIN, the track modes (`MODE1/2352`, `MODE2/2352`, `AUDIO`, etc.), and any track 1 pregap or `INDEX 00` entries.

Run the following PowerShell script separately for each BIN backing file. It reports byte length, 2352-byte alignment, sector count, and SHA-1. SHA-1 is an image-identification value; it only matches a database entry when the database uses the same dump/track representation.

```powershell
$path = "PATH_TO_DISC.bin"
$item = Get-Item -LiteralPath $path
$remainder = $item.Length % 2352
$sectors = [math]::Floor($item.Length / 2352)
$sha1 = (Get-FileHash -LiteralPath $path -Algorithm SHA1).Hash.ToLowerInvariant()

Write-Host "File: $($item.Name)"
Write-Host "Size: $($item.Length) bytes"
Write-Host "2352-byte sectors: $sectors"
Write-Host "Remainder: $remainder bytes"
Write-Host "SHA-1: $sha1"
```

A remainder of zero is expected only when that BIN is stored as a continuous 2352-byte raw-sector stream. Do not apply this assumption to cooked 2048-byte images, 2336-byte sectors, WAV/AIFF audio files, or a mixed-format image without checking its CUE layout first.

### 1.1 Inspect raw sector headers and Mode 2 presence

This script reads the 16-byte raw header at a selected LBA (example: 6181), then scans LBA 0–10000 for sectors whose raw mode byte is `0x02`. It assumes the selected BIN is a 2352-byte raw-sector file and that the CUE's track/file offsets have been accounted for.

```powershell
$path = "PATH_TO_DISC.bin"
$targetLba = 6181
$scanLastLba = 10000
$fs = [System.IO.File]::OpenRead($path)
$buf = New-Object byte[] 16

try {
    $offset = [int64]$targetLba * 2352
    if ($offset + 16 -gt $fs.Length) {
        throw "Target LBA is outside this BIN file."
    }
    [void]$fs.Seek($offset, [System.IO.SeekOrigin]::Begin)
    if ($fs.Read($buf, 0, 16) -ne 16) {
        throw "Could not read target sector header."
    }
    $hex = ($buf | ForEach-Object { $_.ToString("X2") }) -join " "
    Write-Host "LBA $targetLba header: $hex (mode byte 0x$($buf[15].ToString('X2')))"

    $mode2 = New-Object System.Collections.Generic.List[int]
    for ($lba = 0; $lba -le $scanLastLba; $lba++) {
        $offset = [int64]$lba * 2352
        if ($offset + 16 -gt $fs.Length) { break }
        [void]$fs.Seek($offset, [System.IO.SeekOrigin]::Begin)
        if ($fs.Read($buf, 0, 16) -ne 16) { break }
        if ($buf[15] -eq 0x02) { $mode2.Add($lba) }
    }
    Write-Host "Mode 2 sectors in LBA 0..$scanLastLba : $($mode2.Count)"
    Write-Host "First Mode 2 LBAs: $(($mode2 | Select-Object -First 10) -join ', ')"
}
finally {
    $fs.Dispose()
}
```

### 1.2 Check Mode 1 sync, mode byte, and EDC

The following checks raw Mode 1 sectors in the first 12000 LBAs for the standard sync pattern, mode byte `0x01`, and ECMA-130 EDC at byte offset 2064. It prints suspect LBAs and checks the supplied Phase-A LBA list.

**Important:** EDC/structure mismatches are anomalies, not proof of intentional SafeDisc weak sectors. Some protections use deliberately unusual sector properties, but a mismatch must be correlated with the CUE layout, exact LBA, reference-drive behavior, and the game's failure. This script does not verify P/Q ECC parity.

```powershell
$path = "PATH_TO_DISC.bin"
$scanCount = 12000

# ECMA-130 EDC lookup table (reflected polynomial 0xD8018001).
$table = New-Object uint32[] 256
for ($i = 0; $i -lt 256; $i++) {
    [uint32]$c = $i
    for ($bit = 0; $bit -lt 8; $bit++) {
        if (($c -band 1) -ne 0) {
            $c = ($c -shr 1) -bxor [uint32]0xD8018001
        } else {
            $c = $c -shr 1
        }
    }
    $table[$i] = $c
}

$syncExpected = [byte[]](0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00)
$fs = [System.IO.File]::OpenRead($path)
$sector = New-Object byte[] 2352
$bad = New-Object System.Collections.Generic.List[int]

try {
    for ($lba = 0; $lba -lt $scanCount; $lba++) {
        if ($fs.Read($sector, 0, 2352) -ne 2352) { break }
        $syncBad = $false
        for ($j = 0; $j -lt 12; $j++) {
            if ($sector[$j] -ne $syncExpected[$j]) { $syncBad = $true; break }
        }

        [uint32]$crc = 0
        for ($j = 0; $j -lt 2064; $j++) {
            $index = ($crc -bxor [uint32]$sector[$j]) -band 0xFF
            $crc = ($crc -shr 8) -bxor $table[$index]
        }
        $storedEdc = [System.BitConverter]::ToUInt32($sector, 2064)
        if ($syncBad -or $sector[15] -ne 1 -or $crc -ne $storedEdc) {
            $bad.Add($lba)
        }
    }
}
finally {
    $fs.Dispose()
}

$phaseA = @(1082,1273,1697,2085,2367,3008,3298,3535,4600,5367,6118,6181,6186,6409,8160,9596,9602,9925)
$first10 = ($bad | Select-Object -First 10) -join ", "
$last10 = ($bad | Select-Object -Last 10) -join ", "
$range398 = ($bad | Where-Object { $_ -ge 398 -and $_ -le 791 } | Select-Object -First 10) -join ", "
$phaseMatches = ($phaseA | Where-Object { $bad.Contains($_) }) -join ", "

Write-Host "Suspect sectors: $($bad.Count)"
Write-Host "First 10: [$first10]"
Write-Host "Last 10: [$last10]"
Write-Host "Suspects in LBA 398..791: [$range398]"
Write-Host "Suspects in Phase-A list: [$phaseMatches]"
```

The Phase-A list is a diagnostic sample, not a universal SafeDisc signature. Adjust scan ranges only after checking the CUE's file/track offsets. For split-BIN images, run the relevant check on the correct BIN and convert disc LBA to that file's sector offset.

## 2. Guest SPTI / raw SCSI CDB differential probe (`cdcmp.exe`)

The diagnostic source is committed at `tools/cdcmp/cdcmp.c`. Download the precompiled 32-bit Windows XP-compatible executable here: [`cdcmp.exe`](https://github.com/AhayriSG/Y2KBox/raw/353a6685a368c17c5f68a610c301fd6af677bbbf/tools/cdcmp/cdcmp.exe). The executable is also included in the PR branch at `tools/cdcmp/cdcmp.exe`; source is provided for transparency and rebuilding. The binary is a PE32/i386 Windows console program. It sends `IOCTL_SCSI_PASS_THROUGH_DIRECT` requests and prints command success/error, SCSI status, sense key/ASC/ASCQ, information bytes, transfer length, non-zero byte count, CRC-32, and selected response bytes.

### 2.1 Run in Windows XP

1. Mount the **same exact CUE image** in Y2KBox's emulated CD/DVD drive (example `D:`) and in a reference virtual drive (example `E:`, such as Daemon Tools 3.47).
2. Confirm both drives show the same disc and are ready. Do not compare different revisions/discs.
3. Copy `cdcmp.exe` into XP.
4. Open Command Prompt and redirect the output to a file:
   ```bat
   cdcmp.exe D: E: > out.txt
   ```
5. Attach `out.txt` and clearly identify which drive is Y2KBox and which is the reference.

The probe includes INQUIRY, READ CAPACITY, TOC formats 0 and 2, MODE SENSE page 0x2A, DISC INFORMATION, READ CD raw reads at LBAs 16/398/826, READ CD MSF, READ(10) including LBA -73 and 500, and a contiguous raw read of LBA 398–791. It reports response CRCs and failures/sense data. Some drives may legitimately differ in unsupported command fields or response formatting; compare command semantics and the specific failure, not just whole-response CRCs.

## 3. Windows XP Dr. Watson crash capture

If the protected title crashes when launched with the image mounted in Y2KBox:

1. Open **My Computer > Properties > Advanced > Error Reporting** and disable Windows Error Reporting for this test.
2. Run **Start > Run > `drwtsn32 -i`** to register Dr. Watson as the post-mortem debugger.
3. Reproduce the crash once with the same image and note the exact executable and launch sequence.
4. Collect:
   `C:\Documents and Settings\All Users\Application Data\Microsoft\Dr Watson\drwtsn32.log`
5. Include the `FAULT ->` block, registers immediately above it, and the **Stack Back Trace** below it. Attaching the complete log is also useful; redact unrelated personal paths if needed.

A user-mode crash log is not always generated (for example, a hang or host-side QEMU abort may not produce one). State explicitly if no Dr. Watson log was created.

## 4. Y2KBox host CDVD-ATAPI trace

Enable Y2KBox's **CDVD-ATAPI trace logging** for the reproduction. Capture from before launching the game until the failure occurs. Include the trace file (often named `ATAPI.log`) with the report.

The trace should be correlated with `out.txt` by CDB opcode, command fields, LBA/MSF, transfer length, result, and sense `SK/ASC/ASCQ`. Preserve the chronological order; do not trim the command sequence around the first error unless you also provide the complete trace.

## 5. Coding-agent handoff

When asking a coding agent to investigate, provide:
- The exact Y2KBox commit/build and host OS/CPU.
- Game title, disc number/revision, protection/version if known, XP executable and launch method.
- Full CUE text; BIN file sizes, 2352-byte alignment result, SHA-1 values, and sector anomaly output.
- `out.txt` from `cdcmp.exe`, with drive letters identified.
- `drwtsn32.log` or a clear note that no crash log was produced.
- Y2KBox CDVD-ATAPI trace from the same reproduction.
- What happens on the reference virtual drive, and whether the game works there.

Ask the agent to compare the first meaningful divergence between Y2KBox and the reference, identify the specific ATAPI/MMC behavior implicated by evidence, and propose a minimal emulation fix plus a regression test. Do not ask it to guess from the game name alone.

### 5.1 Include the project references in the LLM handoff

Do not send the evidence list alone. **Give the coding agent/LLM the actual Y2KBox project reference source:** [`HANDOFF.md`](../HANDOFF.md), **section 9, “References and resources for development.”** The relevant references are grouped there under the exact headings below. Link this section directly in the prompt, and paste the relevant entries if the agent cannot access the repository.

**CD-ROM, BIN/CUE parsing, and disc-drive behavior** — include the references listed under this heading in `HANDOFF.md` section 9:
- [libcdio](https://github.com/libcdio/libcdio-C) — optical-disc and CUE/BIN handling.
- [qemu-cue-bin](https://github.com/zirize/qemu-cue-bin) — QEMU-based BIN/CUE implementation reference.
- [86Box CD-ROM implementation](https://github.com/86Box/86Box/tree/master/src/cdrom) — CD-ROM device and media behavior.
- [libaaruformat](https://github.com/aaru-dps/libaaruformat), [86Box AaruFormat support](https://github.com/86Box/86Box/pull/7424), [86Box CloneCD/TOC handling](https://github.com/86Box/86Box/pull/7800), and [86Box SBI sidecar support](https://github.com/86Box/86Box/pull/7462) — archival image formats, TOC, and subchannel handling.
- [DuckStation CUE parser](https://github.com/stenzek/duckstation/blob/master/src/util/cd_image_cue.cpp), [Cue sheet format overview](https://emulation.gametechwiki.com/index.php/Cue_sheet_(.cue)), and [GNU ccd2cue CUE-sheet documentation](https://www.gnu.org/software/ccd2cue/manual/html_node/CUE-sheet-format.html#CUE-sheet-format) — parser and format references.
- [Copy protection overview](https://emulation.gametechwiki.com/index.php/Copy_protection) and [Disc-drive emulation overview](https://emulation.gametechwiki.com/index.php/Disc_Drive_emulation) — broader protection and drive-emulation context.

**Copy-protection compatibility references** — include the entries under this heading in `HANDOFF.md` section 9:
- [DiscCheckEmu](https://github.com/Luca1991/DiscCheckEmu) — standard/passive disc checks through API interception; HANDOFF.md explicitly notes that it does not directly handle active SafeDisc or SecuROM protections.
- [SafeDiscLoader2](https://github.com/nckstwrt/SafeDiscLoader2) — SafeDisc compatibility and additional disc-check handling in legacy Windows games.

These references are important context, not optional background. They help the agent distinguish a missing emulation behavior from an image-layout issue, an unsupported protection, or an already-known limitation; they also prevent it from proposing changes that contradict the project's CD-ROM design or claiming compatibility without a reproducible test. The agent must treat external projects as research references, not automatically reusable code or proof of compatibility. Ask it to cite which reference points informed its diagnosis, note any license or implementation constraints before proposing code reuse, and explicitly call out conflicts between reference material and captured evidence.

Use this wording in the coding-agent prompt:

> Investigate this T20a CD copy-protection issue using the attached same-session evidence. First read the Y2KBox project references in [`HANDOFF.md`, section 9 — References and resources for development](../HANDOFF.md#9-references-and-resources-for-development). In particular, use both reference groups: **“CD-ROM, BIN/CUE parsing, and disc-drive behavior”** and **“Copy-protection compatibility references.”** The relevant source projects include libcdio, qemu-cue-bin, 86Box's CD-ROM implementation, libaaruformat and its 86Box integrations, DuckStation's CUE parser, the CUE format documentation, DiscCheckEmu, and SafeDiscLoader2. I am also providing the same-session diagnostic evidence below; do not assume repository access, and use the links/excerpts supplied if you cannot open HANDOFF.md. Treat references as project context and known observations, not proof that the current build behaves identically. Compare the first meaningful Y2KBox/reference-drive divergence, identify the specific ATAPI/MMC behavior supported by the evidence, and propose the smallest justified emulation fix with a regression test. Cite the HANDOFF.md reference entries and external reference details used, distinguish facts from hypotheses, check licensing before suggesting code reuse, and do not claim compatibility without a successful test.

**Project reference links/excerpts to include with this prompt:**
- Y2KBox reference index: [HANDOFF.md — section 9](../HANDOFF.md#9-references-and-resources-for-development)
- CD-ROM, BIN/CUE parsing, and disc-drive behavior: include the complete reference group listed under this heading in HANDOFF.md section 9.
- Copy-protection compatibility references: include the complete reference group listed under this heading in HANDOFF.md section 9.

## 6. Diagnostic submission checklist

For a T20a issue or follow-up, attach these five evidence groups from the same test run:

- [ ] Complete `.cue` text and image/disc identification.
- [ ] PowerShell output: file sizes, sector alignment, SHA-1, raw header/Mode 2 scan, and suspect Mode 1 EDC sectors.
- [ ] `out.txt` from `cdcmp.exe D: E: > out.txt`.
- [ ] `drwtsn32.log` (or FAULT/register/stack excerpt; state if absent).
- [ ] Y2KBox host CDVD-ATAPI trace.

