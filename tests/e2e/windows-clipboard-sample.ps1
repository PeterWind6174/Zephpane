# Manual interop fixture. Run in a user session with pwsh -STA -File.
# No background monitoring. Only the copy buttons replace the clipboard.
# Verification reads only Zephpane-tagged deliveries, never prints contents.
param([string]$SampleFolder, [switch]$LargeImage)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
if ([Threading.Thread]::CurrentThread.ApartmentState -ne 'STA') { throw 'Use -STA' }

function New-ProbeHtml([string]$fragment) {
    $format = "Version:1.0`r`nStartHTML:{0:D10}`r`nEndHTML:{1:D10}`r`nStartFragment:{2:D10}`r`nEndFragment:{3:D10}`r`n"
    $before = '<html><body><!--StartFragment-->'
    $after = '<!--EndFragment--></body></html>'
    $start = ($format -f 0,0,0,0).Length
    $first = $start + $before.Length
    $last = $first + $fragment.Length
    return ($format -f $start,($last+$after.Length),$first,$last) + $before + $fragment + $after
}

$form = [Windows.Forms.Form]::new()
$form.Text = 'Zephpane QA - Clipboard'
$form.StartPosition = 'Manual'
$form.Location = [Drawing.Point]::new(24, 185)
$form.ClientSize = [Drawing.Size]::new(698, 389)
$form.Font = [Drawing.Font]::new('Segoe UI', 11)
$status = [Windows.Forms.Label]::new()
$status.Location = [Drawing.Point]::new(18, 290)
$status.Size = [Drawing.Size]::new(660, 95)
$status.Text = 'Idle. Only a click copies test material. Auto-close in 25 min.'
$form.Controls.Add($status)

function Add-ProbeButton([int]$slot,[string]$label,[scriptblock]$action) {
    $button = [Windows.Forms.Button]::new()
    $button.Size = [Drawing.Size]::new(316, 52)
    $button.Location = [Drawing.Point]::new((18 + ($slot%2)*340), (14 + [Math]::Floor($slot/2)*68))
    $button.Text = $label
    $button.Add_Click({
        try { & $action } catch { $status.Text = 'Unavailable. ' + $_.Exception.GetType().Name }
    }.GetNewClosure())
    $form.Controls.Add($button)
}
Add-ProbeButton 0 'Copy Windows text' {
    [Windows.Forms.Clipboard]::SetText("ZP-WIN-1313 融合测试甲 🌙`r`nSecond line")
    $status.Text = 'Copied W text with Unicode and two lines.'
}
Add-ProbeButton 1 'Check delivered Mac text' {
    $d = [Windows.Forms.Clipboard]::GetDataObject()
    if (!$d -or !$d.GetDataPresent('Zephpane received v1',$false)) {
        $status.Text = 'No Zephpane marker. No content read.'
        return
    }
    $same = $d.GetData('UnicodeText',$false) -ceq 'ZP-MAC-1313 融合测试乙 🌙'
    $status.Text = 'Zephpane marker present. Exact text = ' + $same + '. HTML = ' +
        $d.GetDataPresent('HTML Format',$false) + '. RTF = ' + $d.GetDataPresent('Rich Text Format',$false)
}
Add-ProbeButton 2 'Copy basic RTF' {
    $d = [Windows.Forms.DataObject]::new()
    $d.SetText('ZP-RTF-1313')
    $d.SetData('Rich Text Format',$false,'{\rtf1\ansi{\b ZP-RTF-1313}}')
    [Windows.Forms.Clipboard]::SetDataObject($d,$true)
    $status.Text = 'Copied RTF with a bold label.'
}
Add-ProbeButton 3 'Copy basic HTML' {
    $d = [Windows.Forms.DataObject]::new()
    $d.SetText('ZP-HTML-1313')
    $d.SetData('HTML Format',$false,(New-ProbeHtml '<i>ZP-HTML-1313</i>'))
    [Windows.Forms.Clipboard]::SetDataObject($d,$true)
    $status.Text = 'Copied HTML with an italic label.'
}
$scale = if ($LargeImage) { 10 } else { 1 }
$label = 'Copy image ' + (120*$scale) + ' x ' + (60*$scale)
Add-ProbeButton 4 $label {
    $bitmap = [Drawing.Bitmap]::new((120*$scale),(60*$scale))
    $g = [Drawing.Graphics]::FromImage($bitmap)
    try {
        $g.ScaleTransform($scale, $scale)
        $g.Clear([Drawing.Color]::Teal)
        $g.FillRectangle([Drawing.Brushes]::Gold,60,0,60,60)
        $g.FillRectangle([Drawing.Brushes]::Navy,0,0,15,15)
        [Windows.Forms.Clipboard]::SetImage($bitmap)
        $status.Text = "Copied $($bitmap.Width) x $($bitmap.Height). Navy corner at top left, teal left, gold right."
    } finally { $g.Dispose(); $bitmap.Dispose() }
}
Add-ProbeButton 5 'Copy private-marked test' {
    $d = [Windows.Forms.DataObject]::new()
    $d.SetText('ZP-PRIVATE-TEST-1313')
    $d.SetData('ExcludeClipboardContentFromMonitorProcessing',$false,
        [IO.MemoryStream]::new([byte[]](1,0,0,0)))
    [Windows.Forms.Clipboard]::SetDataObject($d,$true)
    $status.Text = 'Copied synthetic private-marked text. Zephpane must skip it.'
}
Add-ProbeButton 6 'Copy two QA files' {
    if (!$SampleFolder) { $status.Text = 'No QA folder.'; return }
    $list = [Collections.Specialized.StringCollection]::new()
    foreach ($name in 'W-left-1313.txt','W-right-1313.txt') {
        $file = Join-Path $SampleFolder $name
        if (!(Test-Path -LiteralPath $file -PathType Leaf) -or
            ((Get-Item -LiteralPath $file).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            $status.Text = 'No matching QA files.'
            return
        }
        [void]$list.Add($file)
    }
    [Windows.Forms.Clipboard]::SetFileDropList($list)
    $status.Text = 'Offered W-left and W-right. Wait for explicit paste on Mac.'
}
Add-ProbeButton 7 'Check delivered image' {
    $d = [Windows.Forms.Clipboard]::GetDataObject()
    if (!$d -or !$d.GetDataPresent('Zephpane received v1',$false)) {
        $status.Text = 'No Zephpane marker. No content read.'
        return
    }
    $image = [Windows.Forms.Clipboard]::GetImage()
    if (!$image) { $status.Text = 'Zephpane marker present but no bitmap.'; return }
    try {
        $s = [int]($image.Width / 120)
        $same = $s -in 1,10 -and $image.Width -eq 120*$s -and $image.Height -eq 60*$s -and
            $image.GetPixel(1,1).ToArgb() -eq [Drawing.Color]::Navy.ToArgb() -and
            $image.GetPixel((29*$s),(30*$s)).ToArgb() -eq [Drawing.Color]::Teal.ToArgb() -and
            $image.GetPixel((97*$s),(30*$s)).ToArgb() -eq [Drawing.Color]::Gold.ToArgb()
        $status.Text = "Zephpane marker present. Size $($image.Width) x $($image.Height). Sample colors = $same."
    } finally { $image.Dispose() }
}
$timer = [Windows.Forms.Timer]::new()
$timer.Interval = 1500000
$timer.Add_Tick({ $form.Close() })
$timer.Start()
try { [Windows.Forms.Application]::Run($form) } finally { $timer.Dispose(); $form.Dispose() }
