#!/bin/bash
# x87 differential consistency test: host-x87 fast path vs SoftFloat in the same QEMU binary.
# This detects disagreements; it is not an independent hardware-correctness oracle.
# usage: xp/bench/x87cmp.sh BUILD_DIR [TRIALS]   (needs nasm). Exit 1 if any operation differs. Used by CI.
D=${1:-build}; T=${2:-2000}
HERE="$(cd "$(dirname "$0")" && pwd)"
B="$D/qemu-system-i386"; [ -x "$B.exe" ] && B="$B.exe"
nasm -fbin -DTRIALS=$T "$HERE/x87diff_ops.asm" -o "$D/x87ops.img" || exit 1
run() {   # $1 = output file, rest = env assignments
  out=$1; shift; records="${out%.txt}.records"; rm -f "$out.raw" "$out" "$records"
  if env "$@" timeout 200 "$B" -L "$D/pc-bios" -accel tcg -display none -monitor none -serial none -no-reboot \
      -device isa-debug-exit,iobase=0xf4,iosize=0x04 -drive file="$D/x87ops.img",format=raw,if=ide \
      -chardev file,id=d,path="$out.raw" -device isa-debugcon,iobase=0x402,chardev=d >/dev/null 2>&1; then
    qemu_status=0
  else
    qemu_status=$?
  fi
  if [ ! -f "$out.raw" ]; then
    echo "x87cmp: QEMU did not create debug output for $out (exit=$qemu_status)"
    return 1
  fi
  # No checksum match is a test failure, but must not abort before the raw
  # capture and per-case records are preserved for diagnosis under pipefail.
  grep -E '^[0-9A-F]{8}' "$out.raw" | tr -d '\r' | cut -c1-8 | head -46 > "$out" || true
  grep -E '^X87R[0-9A-F]{8}:[0-9A-F]{4}:[0-9A-F]{20}:[0-9A-F]{20}:[0-9A-F]{4}$' "$out.raw" > "$records" || true
  # SeaBIOS also writes to the debugcon port. X87R uniquely marks our records.
  legacy_records=$(grep -Ec '^R[0-9A-F]{8}:[0-9A-F]{4}:[0-9A-F]{20}:[0-9A-F]{20}:[0-9A-F]{4}$' "$out.raw" || true)
  if [ "$legacy_records" -gt 0 ]; then
    echo "x87cmp: $legacy_records non-X87R lines matched the old record shape in $out.raw"
  fi
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" > "$records" || true
  # SeaBIOS also writes to the debugcon port. A one-letter R prefix was
  # ambiguous with unrelated firmware output; X87R uniquely identifies our
  # benchmark records. Report any legacy-shaped collisions for diagnosis.
  legacy_records=$(grep -Ec '^R[0-9A-F]{8}:[0-9A-F]{4}:[0-9A-F]{20}:[0-9A-F]{20}:[0-9A-F]{4}
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" || true)
  if [ "$legacy_records" -gt 0 ]; then
    echo "x87cmp: ignored $legacy_records non-X87R lines matching the old record shape in $out.raw"
  fi
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" > "$records" || true
  # SeaBIOS also writes to the debugcon port. The old one-letter R prefix
  # could collide with firmware output, so X87R uniquely marks benchmark data.
  legacy_records=$(grep -Ec '^R[0-9A-F]{8}:[0-9A-F]{4}:[0-9A-F]{20}:[0-9A-F]{20}:[0-9A-F]{4}  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" > "$records" || true
  # SeaBIOS also writes to the debugcon port. A one-letter R prefix was
  # ambiguous with unrelated firmware output; X87R uniquely identifies our
  # benchmark records. Report any legacy-shaped collisions for diagnosis.
  legacy_records=$(grep -Ec '^R[0-9A-F]{8}:[0-9A-F]{4}:[0-9A-F]{20}:[0-9A-F]{20}:[0-9A-F]{4}
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" || true)
  if [ "$legacy_records" -gt 0 ]; then
    echo "x87cmp: ignored $legacy_records non-X87R lines matching the old record shape in $out.raw"
  fi
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" || true)
  if [ "$legacy_records" -gt 0 ]; then
    echo "x87cmp: $legacy_records non-X87R lines matched the old record shape in $out.raw"
  fi
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" > "$records" || true
  # SeaBIOS also writes to the debugcon port. A one-letter R prefix was
  # ambiguous with unrelated firmware output; X87R uniquely identifies our
  # benchmark records. Report any legacy-shaped collisions for diagnosis.
  legacy_records=$(grep -Ec '^R[0-9A-F]{8}:[0-9A-F]{4}:[0-9A-F]{20}:[0-9A-F]{20}:[0-9A-F]{4}
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
 "$out.raw" || true)
  if [ "$legacy_records" -gt 0 ]; then
    echo "x87cmp: ignored $legacy_records non-X87R lines matching the old record shape in $out.raw"
  fi
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
  if [ ! -s "$out" ]; then
    echo "x87cmp: no checksum output from $out (QEMU exit=$qemu_status; raw bytes=$(wc -c < "$out.raw"))"
    echo "x87cmp: last debug-output lines from $out.raw:"
    tail -n 20 "$out.raw" || true
    return 1
  fi
  # isa-debug-exit returns (value << 1) | 1; the guest deliberately writes
  # zero to port 0xf4 after completing, so status 1 is the expected success.
  if [ "$qemu_status" -ne 1 ]; then
    echo "x87cmp: QEMU exited with unexpected status $qemu_status for $out"
    tail -n 20 "$out.raw" || true
    return 1
  fi
}
run "$D/x87_soft.txt" XPQEMU_NO_HX87=1
run "$D/x87_fast.txt" X=1
names=(fadd0,1 fadd1,0 fsub0,1 fsub1,0 fsubr0,1 fsubr1,0 fmul0,1 fmul1,0 fdiv0,1 fdiv1,0 fdivr0,1 fdivr1,0 fsqrt faddm64 fmulm64 fsubm64 fdivm64 fsubrm32 faddm32 fdivrm32 fldm64 fldm32 fstm64 fstm32 fchs fabs frndint fxch fcom fucom fsubrm64 fdivrm64 fmulm32 fsubm32 fdivm32 fcomm64 fcomm32 fildm32 fiaddm32 fldst1 fstst1 fld1 fldz fcomi fucomi lazy_sw)
n=$(wc -l < "$D/x87_soft.txt")
[ "$n" -eq 46 ] || { echo "x87cmp: expected 46 checksums, got $n (test did not complete)"; exit 1; }
# FRNDINT records retain each randomized input, x87 control word, result,
# and status word. All byte strings are rendered in memory (little-endian) order.
expected_records=$((T * 12))
for mode in soft fast; do
  records="$D/x87_${mode}.records"
  count=$(wc -l < "$records")
  [ "$count" -eq "$expected_records" ] || {
    echo "x87cmp: expected $expected_records FRNDINT records for $mode, got $count"
    exit 1
  }
done

paste "$D/x87_soft.records" "$D/x87_fast.records" | awk -F '\t' '
function hexbyte(x, i, c, n, value) {
  value = 0
  for (i = 1; i <= length(x); i++) {
    c = substr(x, i, 1)
    n = index("0123456789ABCDEF", c) - 1
    value = value * 16 + n
  }
  return value
}
function le16(x) {
  return hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function le32(x) {
  return hexbyte(substr(x, 7, 2)) * 16777216 + hexbyte(substr(x, 5, 2)) * 65536 + hexbyte(substr(x, 3, 2)) * 256 + hexbyte(substr(x, 1, 2))
}
function reverse_bytes(x, i, result) {
  result = ""
  for (i = length(x) - 1; i >= 1; i -= 2) result = result substr(x, i, 2)
  return result
}
{
  if ($1 != $2 && !bad) {
    split($1, s, ":")
    split($2, f, ":")
    cw = le16(s[2])
    pc = int(cw / 256) % 4
    rc = int(cw / 1024) % 4
    pc_name = (pc == 0 ? "24-bit" : pc == 2 ? "53-bit" : pc == 3 ? "64-bit" : "reserved")
    rc_name = (rc == 0 ? "nearest" : rc == 1 ? "down" : rc == 2 ? "up" : "truncate")
    printf "FRNDINT mismatch at trial=%d CW=0x%04X PC=%s RC=%s input80=0x%s\n", le32(substr(s[1], 2)), cw, pc_name, rc_name, reverse_bytes(s[3])
    printf "  SoftFloat: result80=0x%s status16=0x%04X\n", reverse_bytes(s[4]), le16(s[5])
    printf "  Host-x87:  result80=0x%s status16=0x%04X\n", reverse_bytes(f[4]), le16(f[5])
    bad=1
  }
}
END {
  if (bad) exit 1
  print "FRNDINT: all per-case records identical"
}
' || exit 1

paste -d' ' "$D/x87_soft.txt" "$D/x87_fast.txt" | awk -v names="${names[*]}" 'BEGIN{split(names,nm," ")} {if ($1!=$2) {bad++; printf "DIFF %-9s soft=%s fast=%s\n", nm[NR], $1, $2}} END{if (bad) {print "x87cmp: " bad " operation(s) differ"; exit 1} else print "x87cmp: all 46 operation checksums identical (host-x87 vs SoftFloat)"}' || exit 1
