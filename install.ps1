param([switch]$Uninstall)
$ErrorActionPreference='Stop'
$config=Join-Path ([Environment]::GetFolderPath('UserProfile')) 'config.pro'
$enc=[Text.Encoding]::GetEncoding(28591)
$text=if(Test-Path -LiteralPath $config){$enc.GetString([IO.File]::ReadAllBytes($config))}else{''}
$entry=Join-Path $PSScriptRoot 'protk.dat'
$begin='! BEGIN CreoEditBackup'
$end='! END CreoEditBackup'
$clean=[regex]::Replace([string]$text,'(?ms)^! BEGIN CreoEditBackup\r?\n.*?^! END CreoEditBackup(?:\r?\n|$)','')
if(!$Uninstall){
    $dll=Join-Path $PSScriptRoot 'bin\current\EditBackup.dll'
    if(!(Test-Path -LiteralPath $dll)){throw 'Build EditBackup.dll first.'}
    [IO.File]::WriteAllLines($entry,@('NAME EditBackup','STARTUP dll',"EXEC_FILE $dll","TEXT_DIR $PSScriptRoot\text",'REVISION 24','END'),[Text.Encoding]::Default)
    [IO.Directory]::CreateDirectory("$PSScriptRoot\text") | Out-Null
    if($clean -and !$clean.EndsWith([string][char]10)){$clean+=[Environment]::NewLine}
    $clean+="$begin"+[Environment]::NewLine+"protkdat $entry"+[Environment]::NewLine+$end+[Environment]::NewLine
}
if($text -cne $clean){
    $next=$config+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
    [IO.File]::WriteAllText($next,$clean,$enc)
    if(Test-Path -LiteralPath $config){[IO.File]::Replace($next,$config,$next+'.old');[IO.File]::Delete($next+'.old')}else{[IO.File]::Move($next,$config)}
}
Write-Output $config

