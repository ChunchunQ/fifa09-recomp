# Post-codegen fix (14 Dec 2026, FIFA09 pose hunt): ReXGlue's vpkd3d128 FLOAT16 pack writes the half of element x
# into the high 16 bits of the same register's word x, then ORs in the sign bit read back from that word. When the
# destination is also the source (vpkd3d128 v0,v0,...) the sign is already gone: every packed x lost its sign.
# The game packs bone quaternions/translations one float at a time this way (pose stream encoder sub_826D37D0), so
# the render skeleton got |q| -> T-rex arms. Fix: OR the sign into the same expression, read before the store.
$ErrorActionPreference = "Stop"
$dir = Join-Path $PSScriptRoot "..\..\generated\default"
$re = [regex]'(ctx\.(v\d+)\.u16\[(\d)\]) = ([^\r\n]*);(\r?\n)\s*\1 \|= (\(\(ctx\.\2\.u32\[\d\]&0x80000000\)>>16\));'
$total = 0
foreach ($f in Get-ChildItem $dir -Filter "*_recomp.*.cpp") {
  $s = [IO.File]::ReadAllText($f.FullName)
  if (-not $s.Contains("vpkd3d128")) { continue }
  $n = $re.Matches($s).Count
  if ($n -eq 0) { continue }
  $s = $re.Replace($s, '$1 = ($4) | $6;')
  [IO.File]::WriteAllText($f.FullName, $s)
  $total += $n
}
Write-Host "fix_vpkd3d: $total float16 sign stores fixed"
