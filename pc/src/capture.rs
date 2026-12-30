//! Captures whatever Windows is playing, via WASAPI loopback.

use crate::protocol::RATE;
use crate::server::Server;
use std::time::{Duration, Instant};
use windows::core::{w, Result, GUID, PWSTR};
use windows::Win32::Foundation::{CloseHandle, HANDLE, WAIT_OBJECT_0};
use windows::Win32::Media::Audio::*;
use windows::Win32::System::Com::*;
use windows::Win32::System::Threading::*;

const FLOAT: GUID = GUID::from_u128(0x00000003_0000_0010_8000_00aa00389b71);
/// Capture buffer, in 100 ns units. Only a safety margin; it adds no delay.
const BUFFER: i64 = 2_000_000;

/// Streams the default output device while phones are connected. Never returns.
pub fn run(server: &Server) {
    unsafe {
        let _ = CoInitializeEx(None, COINIT_MULTITHREADED);
        let mut task = 0;
        let _ = AvSetMmThreadCharacteristicsW(w!("Pro Audio"), &mut task);
    }
    loop {
        server.wait_for_clients();
        // Unplugging or switching devices ends up here; open the new default one.
        if let Err(e) = unsafe { capture(server) } {
            eprintln!("capture: {e}");
            std::thread::sleep(Duration::from_millis(300));
        }
    }
}

unsafe fn default_device(devices: &IMMDeviceEnumerator) -> Result<(IMMDevice, String)> {
    let device = devices.GetDefaultAudioEndpoint(eRender, eConsole)?;
    let raw: PWSTR = device.GetId()?;
    let id = String::from_utf16_lossy(raw.as_wide());
    CoTaskMemFree(Some(raw.0 as _));
    Ok((device, id))
}

fn stereo_float() -> WAVEFORMATEXTENSIBLE {
    WAVEFORMATEXTENSIBLE {
        Format: WAVEFORMATEX {
            wFormatTag: 0xFFFE, // WAVE_FORMAT_EXTENSIBLE
            nChannels: 2,
            nSamplesPerSec: RATE,
            nAvgBytesPerSec: RATE * 8,
            nBlockAlign: 8,
            wBitsPerSample: 32,
            cbSize: 22,
        },
        Samples: WAVEFORMATEXTENSIBLE_0 { wValidBitsPerSample: 32 },
        dwChannelMask: 3, // front left | front right
        SubFormat: FLOAT,
    }
}

struct Event(HANDLE);
impl Drop for Event {
    fn drop(&mut self) {
        let _ = unsafe { CloseHandle(self.0) };
    }
}

/// Loopback delivers nothing while the PC is silent. Playing silence keeps
/// packets flowing, so the phone does not have to rebuffer at every pause.
unsafe fn start_silence(device: &IMMDevice, format: &WAVEFORMATEXTENSIBLE) -> Result<(IAudioClient, IAudioRenderClient)> {
    let client: IAudioClient = device.Activate(CLSCTX_ALL, None)?;
    client.Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        BUFFER,
        0,
        &format.Format,
        None,
    )?;
    let render: IAudioRenderClient = client.GetService()?;
    fill_silence(&client, &render)?;
    client.Start()?;
    Ok((client, render))
}

unsafe fn fill_silence(client: &IAudioClient, render: &IAudioRenderClient) -> Result<()> {
    let free = client.GetBufferSize()? - client.GetCurrentPadding()?;
    if free > 0 {
        render.GetBuffer(free)?;
        render.ReleaseBuffer(free, AUDCLNT_BUFFERFLAGS_SILENT.0 as u32)?;
    }
    Ok(())
}

unsafe fn capture(server: &Server) -> Result<()> {
    let devices: IMMDeviceEnumerator = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
    let (device, id) = default_device(&devices)?;
    let format = stereo_float();
    let silence = start_silence(&device, &format)?;

    let client: IAudioClient = device.Activate(CLSCTX_ALL, None)?;
    client.Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK
            | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
            | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
            | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        BUFFER,
        0,
        &format.Format,
        None,
    )?;
    let event = Event(CreateEventW(None, false, false, None)?);
    client.SetEventHandle(event.0)?;
    let source: IAudioCaptureClient = client.GetService()?;
    client.Start()?;

    let mut pcm = Vec::new();
    let mut checked = Instant::now();
    while server.has_clients() {
        // The timeout covers drivers that never signal loopback events.
        let signalled = WaitForSingleObject(event.0, 5) == WAIT_OBJECT_0;
        while source.GetNextPacketSize()? > 0 {
            let (mut data, mut frames, mut flags) = (std::ptr::null_mut(), 0, 0);
            source.GetBuffer(&mut data, &mut frames, &mut flags, None, None)?;
            let samples = frames as usize * 2;
            pcm.clear();
            if flags & AUDCLNT_BUFFERFLAGS_SILENT.0 as u32 != 0 {
                pcm.resize(samples, 0);
            } else {
                let input = std::slice::from_raw_parts(data as *const f32, samples);
                pcm.extend(input.iter().map(|s| (s * 32767.0).round() as i16));
            }
            source.ReleaseBuffer(frames)?;
            server.push(&pcm);
        }
        if signalled || checked.elapsed() > Duration::from_millis(50) {
            fill_silence(&silence.0, &silence.1)?;
        }
        if checked.elapsed() > Duration::from_secs(1) {
            checked = Instant::now();
            if default_device(&devices)?.1 != id {
                break;
            }
        }
    }
    client.Stop()?;
    silence.0.Stop()
}
