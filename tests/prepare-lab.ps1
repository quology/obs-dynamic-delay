[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ObsRoot,
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$LabDirectory,
    [ValidateSet('Black','Image','Video')][string]$Holding = 'Black',
    [ValidateSet('x264','nvenc')][string]$Encoder = 'x264',
    [string]$MediaPath,
    [ValidateRange(1,300)][int]$Seconds = 3,
    [ValidateRange(0,63)][int]$ExtraAudioMixes = 0,
    [ValidateRange(1024,65535)][int]$WebSocketPort = 24455,
    [ValidateRange(1024,65535)][int]$RtmpPort = 21935,
    [switch]$LiveWhileBuffering,
    [switch]$TwitchVod,
    [switch]$Reconnect
)
$ErrorActionPreference = 'Stop'
$ObsRoot = (Resolve-Path $ObsRoot).Path
$LabDirectory = [System.IO.Path]::GetFullPath($LabDirectory)
if ($LabDirectory -eq $ObsRoot -or $LabDirectory.StartsWith($ObsRoot.TrimEnd('\') + '\', 'OrdinalIgnoreCase')) {
    throw 'Use a lab directory outside the OBS installation.'
}
if (Test-Path -LiteralPath $LabDirectory) {
    throw 'Use a new lab directory for each controlled profile.'
}
if ($Holding -ne 'Black') { $MediaPath = (Resolve-Path $MediaPath).Path }
& robocopy $ObsRoot $LabDirectory /E /XF '*.pdb' /XD (Join-Path $ObsRoot 'config') (Join-Path $ObsRoot 'plugins') (Join-Path $ObsRoot 'obs-plugins') /NFL /NDL /NJH /NJS /NP
if ($LASTEXITCODE -ge 8) { throw 'Could not copy OBS into the isolated lab.' }
& cmake --install $BuildDirectory --prefix (Join-Path $LabDirectory 'plugins')
if ($LASTEXITCODE) { throw 'Could not stage the compiled plugin.' }

$Root = Join-Path $LabDirectory 'config/obs-studio'
$Profile = Join-Path $Root 'basic/profiles/DelayLab'
$WebSocket = Join-Path $Root 'plugin_config/obs-websocket'
$Plugin = Join-Path $Root 'plugin_config/obs-dynamic-delay'
New-Item -ItemType Directory -Force $Profile,$WebSocket,$Plugin,(Join-Path $Root 'basic/scenes') | Out-Null
@'
[General]
FirstRun=true
EnableAutoUpdates=false
[Basic]
Profile=DelayLab
ProfileDir=DelayLab
SceneCollection=DelayLab
SceneCollectionFile=DelayLab
'@ | Set-Content (Join-Path $Root 'user.ini') -Encoding ascii
$ReconnectSetting = $Reconnect.ToString().ToLowerInvariant()
$VodSetting = $TwitchVod.ToString().ToLowerInvariant()
$Mode = if ($Encoder -eq 'nvenc') { 'Advanced' } else { 'Simple' }
$RecordingFolder = (Join-Path $LabDirectory 'recordings').Replace('\', '/')
New-Item -ItemType Directory -Force $RecordingFolder | Out-Null
@"
[General]
Name=DelayLab
[Video]
BaseCX=640
BaseCY=360
OutputCX=640
OutputCY=360
FPSCommon=30
[Output]
Mode=$Mode
DelayEnable=false
Reconnect=$ReconnectSetting
RetryDelay=2
MaxRetries=8
[SimpleOutput]
StreamEncoder=$Encoder
VBitrate=1800
ABitrate=128
UseAdvanced=true
x264Preset=veryfast
x264Settings=keyint=30 bframes=2
VodTrackEnabled=$VodSetting
RecQuality=Stream
RecRB=true
RecRBTime=10
FilePath=$RecordingFolder
[AdvOut]
Encoder=obs_nvenc_h264_tex
AudioEncoder=ffmpeg_aac
TrackIndex=1
VodTrackEnabled=$VodSetting
VodTrackIndex=2
RecType=Standard
RecEncoder=none
RecRB=true
RecRBTime=10
RecFilePath=$RecordingFolder
RecFormat2=mkv
[Audio]
SampleRate=48000
ChannelSetup=Stereo
[Stream1]
EnableMultitrackVideo=false
"@ | Set-Content (Join-Path $Profile 'basic.ini') -Encoding ascii
if ($Encoder -eq 'nvenc') {
    '{"rate_control":"CBR","bitrate":1800,"keyint_sec":1,"profile":"high","bf":2,"lookahead":false}' |
        Set-Content (Join-Path $Profile 'streamEncoder.json') -Encoding ascii
}
$Service = @{type='rtmp_custom';settings=@{server="rtmp://127.0.0.1:$RtmpPort/ingest";key='controlled-test-key';use_auth=$false}}
if ($TwitchVod) {
    $Service.type = 'rtmp_common'
    $Service.settings.service = 'Twitch'
}
$Service |
    ConvertTo-Json -Depth 5 | Set-Content (Join-Path $Profile 'service.json') -Encoding utf8
@{server_enabled=$true;server_port=$WebSocketPort;auth_required=$true;server_password='isolated-obs-test'} |
    ConvertTo-Json | Set-Content (Join-Path $WebSocket 'config.json') -Encoding utf8
$DelaySettings = @{seconds=$Seconds;capacityMiB=64;screen=@{Black=0;Image=1;Video=2}[$Holding];countdown=$true;
    path=$MediaPath;extraAudioMixes=$ExtraAudioMixes}
if (!$LiveWhileBuffering) { $DelaySettings.liveWhileBuffering = $false }
$DelaySettings | ConvertTo-Json | Set-Content (Join-Path $Plugin 'settings.json') -Encoding utf8
$Exe = Join-Path $LabDirectory 'bin/64bit/obs64.exe'
$Process = Start-Process $Exe -WorkingDirectory (Split-Path $Exe) -ArgumentList '--portable','--multi','--profile',
    'DelayLab','--collection','DelayLab','--disable-shutdown-check' -WindowStyle Hidden -PassThru
Write-Output $Process.Id
