# Measure the six synthetic TF_N11_OUTPUT_LINE rows in the N11 original post-cancel controls.
param([Parameter(Mandatory=$true)][string] $Frame)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$path = (Resolve-Path -LiteralPath $Frame).Path
$image = [Drawing.Bitmap]::new($path)
try {
    if ($image.Width -ne 1024 -or $image.Height -ne 768) { throw 'Expected the frozen N11 primary display' }
    $rows = [Collections.Generic.List[object]]::new()
    $line = $null
    for ($y = 215; $y -lt 334; ++$y) {
        $left = 725
        $right = -1
        $count = 0
        for ($x = 395; $x -lt 725; ++$x) {
            $c = $image.GetPixel($x, $y)
            $low = [Math]::Min($c.R, [Math]::Min($c.G, $c.B))
            $high = [Math]::Max($c.R, [Math]::Max($c.G, $c.B))
            if ($low -ge 130 -and ($high - $low) -le 36) {
                $left = [Math]::Min($left, $x)
                $right = $x + 1
                ++$count
            }
        }
        if ($count -lt 5) { continue }
        # Merge the horizontal strokes of a glyph, preserving the blank interline gap.
        if ($null -eq $line -or ($y - $line.bottom) -gt 5) {
            $line = [ordered]@{ left=$left; top=$y; right=$right; bottom=($y+1) }
            $rows.Add($line)
        } else {
            $line.left = [Math]::Min($line.left, $left)
            $line.right = [Math]::Max($line.right, $right)
            $line.bottom = $y + 1
        }
    }
    if ($rows.Count -ne 6) { throw "Expected six marker rows, found $($rows.Count)" }
    $spacing = @(for ($i=1; $i -lt $rows.Count; ++$i) { $rows[$i].top - $rows[$i-1].top })
    [pscustomobject]@{
        frame_sha256 = (Get-FileHash -LiteralPath $path).Hash.ToLowerInvariant()
        measured_ink_boxes = @($rows.ToArray())
        successive_top_y_deltas = $spacing
    } | ConvertTo-Json -Depth 4
} finally {
    $image.Dispose()
}
