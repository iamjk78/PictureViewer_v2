# Converts an Office document to PDF through COM automation of the installed
# Microsoft Office. ASCII only: Windows PowerShell 5.1 reads this file as ANSI.
param([string]$InputPath, [string]$OutputPath)
$ErrorActionPreference = 'Stop'
# Redirected output uses the OEM code page by default; the caller expects UTF-8.
try { [Console]::OutputEncoding = New-Object Text.UTF8Encoding $false } catch { }

$extension = [IO.Path]::GetExtension($InputPath).ToLowerInvariant()
$app = $null
$document = $null
$blank = $null
# A dummy password makes protected files fail instead of waiting on a dialog.
$password = 'pv-no-password'

try {
    if ($extension -eq '.doc' -or $extension -eq '.docx') {
        $app = New-Object -ComObject Word.Application
        $app.DisplayAlerts = 0
        $app.AutomationSecurity = 3   # never run macros
        # Do not fetch linked content. These are persistent user options:
        # remember them and restore afterwards.
        $linksAtOpen = $app.Options.UpdateLinksAtOpen
        $fieldsAtPrint = $app.Options.UpdateFieldsAtPrint
        $linksAtPrint = $app.Options.UpdateLinksAtPrint
        $app.Options.UpdateLinksAtOpen = $false
        $app.Options.UpdateFieldsAtPrint = $false
        $app.Options.UpdateLinksAtPrint = $false
        $document = $app.Documents.Open($InputPath, $false, $true, $false, $password)
        $document.ExportAsFixedFormat($OutputPath, 17)
    } elseif ($extension -eq '.xls' -or $extension -eq '.xlsx') {
        $app = New-Object -ComObject Excel.Application
        $app.DisplayAlerts = $false
        $app.AskToUpdateLinks = $false
        $app.AutomationSecurity = 3
        $app.EnableEvents = $false
        # Show stored values only, never recalculate. The mode can be set only
        # with a workbook open, and later workbooks then keep it.
        $blank = $app.Workbooks.Add()
        $app.Calculation = -4135      # xlCalculationManual
        $app.CalculateBeforeSave = $false
        $document = $app.Workbooks.Open($InputPath, 0, $true, [Type]::Missing, $password)
        $document.ExportAsFixedFormat(0, $OutputPath)
    } else {
        # PowerPoint is single-instance: this may be the one the user works in.
        $app = New-Object -ComObject PowerPoint.Application
        $previousSecurity = $app.AutomationSecurity
        $app.AutomationSecurity = 3
        $document = $app.Presentations.Open($InputPath, -1, 0, 0)
        $document.SaveAs($OutputPath, 32)
    }
} finally {
    if ($document -ne $null) {
        if ($extension -like '.ppt*') { $document.Close() } else { $document.Close($false) }
    }
    if ($blank -ne $null) { $blank.Close($false) }
    if ($app -ne $null) {
        if ($linksAtOpen -ne $null) {
            $app.Options.UpdateLinksAtOpen = $linksAtOpen
            $app.Options.UpdateFieldsAtPrint = $fieldsAtPrint
            $app.Options.UpdateLinksAtPrint = $linksAtPrint
        }
        if ($extension -like '.ppt*') {
            if ($previousSecurity -ne $null) { $app.AutomationSecurity = $previousSecurity }
            if ($app.Presentations.Count -eq 0) { $app.Quit() }
        } else {
            $app.Quit()
        }
        [void][Runtime.InteropServices.Marshal]::ReleaseComObject($app)
    }
}
