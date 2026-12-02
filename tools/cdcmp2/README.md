# cdcmp2 — extended CD diagnostic probe

`cdcmp2` is the extended Windows XP guest CD differential diagnostic utility that complements [`cdcmp`](../cdcmp/README.md).

- **Download:** [prebuilt `cdcmp2.exe` (32-bit Windows XP-compatible)](https://github.com/AhayriSG/Y2KBox/raw/2045ef08d8e25741dc8a70a2b0fff93715e96601/tools/cdcmp2/cdcmp2.exe)
- **Source:** [`cdcmp2.c`](https://github.com/AhayriSG/Y2KBox/blob/2045ef08d8e25741dc8a70a2b0fff93715e96601/tools/cdcmp2/cdcmp2.c)
- **Run instructions and diagnostic interpretation:** [T20a CD copy-protection diagnostic guide](../../docs/T20A_CD_COPY_PROTECTION_DIAGNOSTICS.md#22-extended-guest-api--ioctl-differential-probe-cdcmp2exe)

Run it in Windows XP with the same disc mounted as D: in Y2KBox and E: in the reference virtual drive:

```bat
cdcmp2.exe D: E: > out2.txt
```

Attach `out2.txt` and identify which drive is Y2KBox and which is the reference. Keep the disc image and drive assignments identical for the comparison.
