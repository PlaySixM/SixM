# Keep an integration client alive until the observer receives the evidence it is testing.
# Files stay readable while the client runs. Cleanup kills only this test's own process.
function Start-ObservedClient([string]$Executable, [string[]]$Arguments, [string]$LogBase){
    $info=[Diagnostics.ProcessStartInfo]::new()
    $info.FileName=$Executable
    # Callers use the same individually quoted tokens as their other process launches.
    $info.Arguments=($Arguments+@('--interactive','1')) -join ' '
    $info.UseShellExecute=$false
    $info.CreateNoWindow=$true
    $info.RedirectStandardInput=$true
    $info.RedirectStandardOutput=$true
    $info.RedirectStandardError=$true
    $child=@{}
    try{
        $child.out=[IO.FileStream]::new("$LogBase.jsonl",'CreateNew','Write','ReadWrite',1)
        $child.err=[IO.FileStream]::new("$LogBase.err",'CreateNew','Write','ReadWrite',1)
        $child.p=[Diagnostics.Process]::Start($info)
        $child.stdout=$child.p.StandardOutput.BaseStream.CopyToAsync($child.out)
        $child.stderr=$child.p.StandardError.BaseStream.CopyToAsync($child.err)
        return $child
    }catch{Close-ObservedClient $child; throw}
}
function Close-ObservedClient($Child){
    if(!$Child){return}
    try{
        if($Child.p -and !$Child.p.HasExited){
            $Child.p.Kill()
            $Child.p.WaitForExit()
        }
        foreach($task in $Child.stdout,$Child.stderr){if($task){$task.GetAwaiter().GetResult() | Out-Null}}
    }finally{
        foreach($item in $Child.out,$Child.err,$Child.p){if($item){$item.Dispose()}}
    }
}
