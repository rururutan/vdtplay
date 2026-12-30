# Draw the original VDTplay mark at each Windows icon size.
Add-Type -AssemblyName System.Drawing
$sizes = 16,20,24,32,40,48,64,96,128,256
$images = foreach ($size in $sizes) {
    $bmp = [Drawing.Bitmap]::new($size,$size)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.ScaleTransform($size/256,$size/256)
    $shape = [Drawing.Drawing2D.GraphicsPath]::new()
    $shape.AddArc(8,8,102,102,180,90)
    $shape.AddArc(146,8,102,102,270,90)
    $shape.AddArc(146,146,102,102,0,90)
    $shape.AddArc(8,146,102,102,90,90)
    $shape.CloseFigure()
    $bg = [Drawing.Drawing2D.LinearGradientBrush]::new([Drawing.Rectangle]::new(0,0,256,256),
        [Drawing.Color]::FromArgb(42,53,88),[Drawing.Color]::FromArgb(13,18,38),60.0)
    $g.FillPath($bg,$shape)
    $teal = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(94,239,209))
    $blue = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(94,155,255))
    function Add-Polygon($brush, $xy) {
        $points = for($i=0;$i -lt $xy.Length;$i+=2) {
            [Drawing.Point]::new($xy[$i],$xy[$i+1])
        }
        $g.FillPolygon($brush,[Drawing.Point[]]$points)
    }
    Add-Polygon $blue @(30,67,64,67,112,189,78,189)
    Add-Polygon $teal @(78,67,113,67,139,136,166,120,142,107,127,67,228,126,116,193)
    if ($size -ge 32) {
        $g.FillRectangle($teal,43,40,54,7)
        $g.FillRectangle($blue,105,40,22,7)
        $g.FillRectangle($blue,142,206,59,7)
    }
    $stream = [IO.MemoryStream]::new()
    $bmp.Save($stream,[Drawing.Imaging.ImageFormat]::Png)
    ,$stream.ToArray()
    $stream.Dispose()
    $shape.Dispose()
    $bg.Dispose()
    $teal.Dispose()
    $blue.Dispose()
    $g.Dispose()
    $bmp.Dispose()
}
$writer = [IO.BinaryWriter]::new([IO.File]::Create((Join-Path $PSScriptRoot 'VDTplay.ico')))
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$sizes.Length)
    $offset = 6 + 16*$sizes.Length
    for($i=0;$i -lt $sizes.Length;$i++){
        $writer.Write([byte]($sizes[$i]%256))
        $writer.Write([byte]($sizes[$i]%256))
        $writer.Write([uint16]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([int]$images[$i].Length)
        $writer.Write([int]$offset)
        $offset += $images[$i].Length
    }
    foreach($image in $images){$writer.Write([byte[]]$image)}
} finally { $writer.Dispose() }
