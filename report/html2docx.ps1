# Mo BaoCao_sbpipe.html bang Word, nhung anh vao tai lieu, luu .docx va .pdf
$ErrorActionPreference = 'Stop'
$dir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$html = Join-Path $dir 'BaoCao_sbpipe.html'
$docx = Join-Path $dir 'BaoCao_sbpipe.docx'
$pdf  = Join-Path $dir 'BaoCao_sbpipe.pdf'

$word = New-Object -ComObject Word.Application
$word.Visible = $false
$word.DisplayAlerts = 0
try {
    $doc = $word.Documents.Open($html, $false, $true)
    $doc.ActiveWindow.View.Type = 3          # wdPrintView
    foreach ($s in @($doc.InlineShapes)) {
        if ($s.LinkFormat -ne $null) {
            $s.LinkFormat.SavePictureWithDocument = $true
            $s.LinkFormat.BreakLink()
        }
    }
    # Moi bang co theo be rong trang (Word bo qua do rong cot khi nhap HTML)
    $ps = $doc.PageSetup
    $avail = $ps.PageWidth - $ps.LeftMargin - $ps.RightMargin - 4
    foreach ($t in @($doc.Tables)) {
        $t.AllowAutoFit = $false
        $t.Rows.LeftIndent = 0
        $total = 0.0
        foreach ($c in @($t.Columns)) { $total += $c.Width }
        if ($total -gt 0) {
            $k = $avail / $total
            foreach ($c in @($t.Columns)) { $c.Width = $c.Width * $k }
        }
        $t.Rows.AllowBreakAcrossPages = $true
    }
    # Danh so trang o chan trang
    $footer = $doc.Sections.Item(1).Footers.Item(1)
    [void]$footer.PageNumbers.Add(1, $true)   # wdAlignPageNumberCenter

    $doc.SaveAs2([string]$docx, 16)        # wdFormatDocumentDefault
    $doc.SaveAs2([string]$pdf, 17)        # wdFormatPDF
    $n = $doc.ComputeStatistics(2)           # wdStatisticPages
    Write-Output "pages=$n"
    $doc.Close(0)
} finally {
    $word.Quit()
    [System.Runtime.InteropServices.Marshal]::ReleaseComObject($word) | Out-Null
}
