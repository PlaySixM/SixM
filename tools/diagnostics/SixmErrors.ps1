# The SixM error registry for PowerShell components (tools/diagnostics/errors.json). Dot-source it.
# Format-SixmError turns a raw failure message into "SIXM-XXX-NNNN: <title>. <message> <first fix>".
$script:SixmErrorRegistry = $null
function Get-SixmError([string]$message, [string]$registry = (Join-Path $PSScriptRoot 'errors.json')) {
    if (!$script:SixmErrorRegistry) {
        try { $script:SixmErrorRegistry = (Get-Content -Raw -LiteralPath $registry | ConvertFrom-Json).errors } catch { return $null }
    }
    # CultureInvariant: -match folds case by the region format, and a Turkish one makes "I" a dotless "ı" (SIXM-INSTALL-*).
    foreach ($e in $script:SixmErrorRegistry) {
        if ($e.match -and [regex]::IsMatch($message, "(?i)$($e.match)", 'IgnoreCase,CultureInvariant')) { return $e }
    }
    return @($script:SixmErrorRegistry | Where-Object code -eq 'SIXM-GEN-1000')[0]
}
function Format-SixmError([string]$message) {
    if ([regex]::IsMatch($message, '^SIXM-[A-Z]+-\d{4}:', 'IgnoreCase,CultureInvariant')) { return $message }
    $e = Get-SixmError $message
    if (!$e) { return $message }
    return "$($e.code): $($e.title). $message $($e.resolution[0])"
}
