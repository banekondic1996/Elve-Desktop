# Persistent master-volume helper. Commands on stdin: get | set <0-100> | mute | unmute | toggle
# Prints "vol <0-100> <0|1>" after every command and whenever the volume changes elsewhere.
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
[Guid("5CDF2C82-841E-4546-9722-0CF74078229A"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IAudioEndpointVolume {
  int RegisterControlChangeNotify(IntPtr p); int UnregisterControlChangeNotify(IntPtr p); int GetChannelCount(out uint n);
  int SetMasterVolumeLevel(float l, ref Guid c); int SetMasterVolumeLevelScalar(float l, ref Guid c);
  int GetMasterVolumeLevel(out float l); int GetMasterVolumeLevelScalar(out float l);
  int SetChannelVolumeLevel(uint c, float l, ref Guid g); int SetChannelVolumeLevelScalar(uint c, float l, ref Guid g);
  int GetChannelVolumeLevel(uint c, out float l); int GetChannelVolumeLevelScalar(uint c, out float l);
  int SetMute([MarshalAs(UnmanagedType.Bool)] bool m, ref Guid c); int GetMute([MarshalAs(UnmanagedType.Bool)] out bool m);
}
[Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IMMDevice { int Activate(ref Guid id, int ctx, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
[Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IMMDeviceEnumerator { int EnumAudioEndpoints(int f, int s, out IntPtr d); int GetDefaultAudioEndpoint(int f, int r, out IMMDevice d); }
[ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] public class MMDeviceEnumerator { }
public static class Vol {
  static IAudioEndpointVolume V() {
    var e = (IMMDeviceEnumerator)(new MMDeviceEnumerator()); IMMDevice d; e.GetDefaultAudioEndpoint(0, 1, out d);
    Guid iid = typeof(IAudioEndpointVolume).GUID; object o; d.Activate(ref iid, 23, IntPtr.Zero, out o); return (IAudioEndpointVolume)o; }
  static Guid ctx = Guid.Empty;
  public static string Get() { var v = V(); float l; bool m; v.GetMasterVolumeLevelScalar(out l); v.GetMute(out m);
    return "vol " + Math.Round(l * 100) + " " + (m ? 1 : 0); }
  public static void Set(int p) { var v = V(); v.SetMasterVolumeLevelScalar(Math.Max(0, Math.Min(100, p)) / 100f, ref ctx); }
  public static void Mute(bool m) { var v = V(); v.SetMute(m, ref ctx); }
  public static bool IsMuted() { var v = V(); bool m; v.GetMute(out m); return m; }
}
'@
$last = ''
$reader = [Console]::In
$task = $null
while ($true) {
  if ($task -eq $null) { $task = $reader.ReadLineAsync() }
  if ($task.Wait(500)) {
    $line = $task.Result; $task = $null
    if ($line -eq $null) { break }
    $p = $line.Trim().Split(' ')
    try {
      switch ($p[0]) {
        'set' { [Vol]::Set([int]$p[1]) }
        'mute' { [Vol]::Mute($true) }
        'unmute' { [Vol]::Mute($false) }
        'toggle' { [Vol]::Mute(-not [Vol]::IsMuted()) }
      }
    } catch {}
    $last = ''
  }
  try { $s = [Vol]::Get(); if ($s -ne $last) { $last = $s; [Console]::Out.WriteLine($s); [Console]::Out.Flush() } } catch {}
}
