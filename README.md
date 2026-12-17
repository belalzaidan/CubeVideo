# Cube Video for Meta Quest

Plays a cubemap-projected video or a basic RTP/H.264 stream all around the viewer on Meta Quest 2, Quest Pro and Quest 3/3S.
It is written in C++ with OpenXR and OpenGL ES 3. It uses no engine and no Java.

```
video.mp4 ─► AMediaExtractor ─┐
                              ├─► AMediaCodec (HW decode) ─► AImageReader (GPU buffers)
RTP/H.264 ─► RTP depacketizer ─┘
                                                                │ AHardwareBuffer → EGLImage
                                                                ▼ (zero copy)
                                                  GL_TEXTURE_EXTERNAL_OES (the 3x2 atlas)
                                                                │
                 ┌──────────────── cube layer path (default) ───┴─── eye-buffer path (fallback) ───┐
                 ▼                                                                                   ▼
   6 tiny passes unpack the atlas into a cube-map swapchain,       multiview pass draws a unit cube around
   only when a new video frame arrives; the compositor samples      each eye (rotation only) every display
   it every display frame (XR_KHR_composition_layer_cube)           frame (XrCompositionLayerProjection)
```

## Source layout

| File | What it does |
|---|---|
| `app/src/main/cpp/main.cpp` | `android_main`: start-up, event loop, shutdown |
| `app/src/main/cpp/xr_app.*` | OpenXR instance/session/space, swapchains, picking the render path, frame loop |
| `app/src/main/cpp/egl_context.*` | Headless GLES 3 context and extension entry points |
| `app/src/main/cpp/video_decoder.*` | File/stream input and hardware decode into an `AImageReader` |
| `app/src/main/cpp/rtp_h264_receiver.*` | Minimal unicast RTP/H.264 depacketizer driven by an SDP file |
| `app/src/main/cpp/renderer.*` | Zero-copy frame binding, the shaders, the cube-face and multiview passes |
| `app/src/main/cpp/layout.*` | Reads `cubemap.cfg` (atlas layout, EAC, stereo, yaw, …) |
| `tools/cubemap.cfg` | Annotated example config |
| `tools/make_test_pattern.py` | Makes a labelled test video in the default layout |

## Build

1. Install Android Studio (Ladybug or newer). In the SDK Manager, install **NDK 27.2.12479018** and **CMake 3.22.1**.
   For another NDK version, change `ndkVersion` in `app/build.gradle.kts`.
2. Open this folder in Android Studio and let Gradle sync. The OpenXR loader comes from Maven Central
   (`org.khronos.openxr:openxr_loader_for_android`).
3. Build the APK: **Build ▸ Build APK(s)**. From the command line, once Android Studio has created the
   Gradle wrapper, run `./gradlew assembleDebug`.

## Install and run

Turn on developer mode on the headset (Meta Horizon phone app ▸ Devices ▸ Developer mode), plug it in and allow USB debugging.

Install the app:

```bash
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

Make a test video (used below as an example RTP sender source):

On Windows, use the `python` command for the Python installation with Pillow:

```powershell
python tools\make_test_pattern.py -o test_cubemap.mp4
```

On macOS or Linux:

```bash
python3 tools/make_test_pattern.py -o test_cubemap.mp4
```

### Play a unicast RTP/H.264 stream (prototype)

The app uses `stream.sdp` if it exists in its external files folder; otherwise it falls back to `video.mp4`.
The included [tools/stream.sdp](./tools/stream.sdp) template configures UDP port 5004 and payload type 96:

`5004` is the UDP port the Quest listens on; `96` is the RTP payload type and must match the sender.
The receiver binds to all network interfaces. The SDP connection address is not used for binding.
Push the file to the app's external files folder:

```bash
adb push tools/stream.sdp /sdcard/Android/data/com.example.cubevideo/files/stream.sdp
```

Find the Quest's reachable Wi-Fi IP address, then start the app and send an H.264 stream from a PC
on the same network (replace the address as needed):

```bash
ffmpeg -re -stream_loop -1 -i test_cubemap.mp4 -an \
  -c:v libx264 -preset ultrafast -tune zerolatency -bf 0 -g 30 \
  -x264-params repeat-headers=1 -f rtp rtp://192.168.1.50:5004
```

Start the sender within 15 seconds of launching the app when the SDP does not include
`sprop-parameter-sets`. The receiver waits for in-band SPS/PPS and an IDR keyframe to configure the
hardware decoder. The stream must be H.264/AVC, use RTP clock rate 90000, and contain the same 3x2
cubemap layout expected by `cubemap.cfg`. Allow inbound UDP port 5004 on the Quest/network.

This is an experimental unicast receiver: it handles single-NAL, STAP-A and FU-A RTP payloads, but
does not implement packet reordering/retransmission, RTCP, audio, multicast, RTSP negotiation,
or reconnection/keyframe requests. It is intended for a trusted local network, not an exposed or
untrusted network. A production receiver should use a mature media stack and add stream recovery.

### Play a file

When no `stream.sdp` file exists, push the video to the app's folder (it must be named `video.mp4` there):

```bash
adb shell mkdir -p /sdcard/Android/data/com.example.cubevideo/files
```

```bash
adb push test_cubemap.mp4 /sdcard/Android/data/com.example.cubevideo/files/video.mp4
```

Optionally push a config, if the layout differs from the default:

```bash
adb push tools/cubemap.cfg /sdcard/Android/data/com.example.cubevideo/files/cubemap.cfg
```

Start the app from **Library ▸ Unknown sources ▸ Cube Video**, or with:

```bash
adb shell am start -n com.example.cubevideo/android.app.NativeActivity
```

Follow its logs:

```bash
adb logcat -s CubeVideo
```

The scene's "front" is the direction you face when the app starts. Hold the Meta button to recenter.

## Checking the layout with the test pattern

Run the test pattern first. It confirms the face order and orientation before you use real content:

- Looking ahead shows **FRONT -Z**. Turning right shows **RIGHT +X**, and so on.
- On the four side faces, **▲ TOP** points up and the text reads normally, not mirrored.
- Look up from the front. **UP +Y** should read upright, with ▲ TOP pointing away from you.
  Look down: **DOWN -Y** should be upright, with ▲ TOP pointing forward.
- Grid lines should continue straight across the edges between faces.

If something is wrong:

- **Everything is upside down:** set `flip_v = 1`.
- **Mirrored in the default cube-layer mode, but correct with `mode = eye`:** set `cube_flip_z = 1`.
- **One face is wrong:** fix that face's line in `cubemap.cfg`, as `column row [clockwise rotation] [mirrored]`.

## Converting your own content

Any 360° equirectangular video can be converted to the default layout with ffmpeg's `v360` filter
(4320×2880 gives 1440 px per face):

```bash
ffmpeg -i input_equirect.mp4 -vf "v360=e:c3x2:out_forder=rludfb:w=4320:h=2880" -c:v libx265 -crf 18 -preset slow -an video.mp4
```

Check the result with the seam test above. If ffmpeg's face orientation differs from the app's convention
for any face, adjust that face in `cubemap.cfg`.

For other layouts (6×1, 1×6, 4×3 cross, YouTube EAC):

- set `grid`;
- set the six face lines;
- set `eac = 1` for equi-angular content.

**Stereo:** set `stereo = tb` (top/bottom) or `lr` (left/right). In cube-layer mode, each eye gets its own cube.

### Decoder limits (Quest 2)

Quest 2 handles roughly 5760×2880 at 60 fps, or about 8K at 30 fps, in HEVC. The exact limit depends on profile and level.
If the decoder refuses a file, `logcat` shows `could not create/configure`.
A 3×2 atlas with 1440–1920 px faces is a good balance between quality and decode load.

## Design notes

- **Zero copy:** decoded frames never touch the CPU. Each `AImage` is wrapped as an EGLImage and
  sampled as `samplerExternalOES`, so the GPU does the YUV→RGB conversion.
  The previous frame goes back to the decoder with a native fence (`AImage_deleteAsync`), so nothing waits on the GPU.
- **Cube layer (default):** the compositor samples the cube map once per display frame at full display
  resolution, with timewarp. The app redraws it only when a new video frame arrives,
  for example 30 times a second against the display's 72/90/120 Hz.
  This is the cheapest path and the sharpest, because the image is resampled only once.
- **Eye-buffer fallback:** a single multiview draw of a 12-triangle cube per display frame.
  The view uses only the head's rotation, so the content sits at infinity.
  Sphere vs. cube geometry makes no difference: colour is looked up by view direction.
- **Colour:** when the runtime provides an sRGB swapchain, the shader decodes the video's sRGB values to linear first,
  so they aren't encoded twice.
- **Seams:** face lookups are inset by half a texel, so bilinear filtering never mixes in a neighbouring face.

## Not done yet

- **Audio** is ignored. The quickest way to add it is a second `AMediaCodec` for the audio track,
  played through AAudio and used as the master clock.
- **No playback controls** (pause, seek, choosing a file). Controller input would come through OpenXR actions.
- **Not yet built or tested on a device.** The code was written without an Android SDK on hand.
  Expect a few compile fixes on the first build.
