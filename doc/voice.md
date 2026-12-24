# Voice

Second Life voice runs over WebRTC; the old Vivox service is retired on the main grid, so Prism supports WebRTC only.
[voice-protocol.md](voice-protocol.md) is the protocol as learnt from Linden's viewer (read for the protocol only;
no code was taken from it).

## Library

Prism uses Linden Lab's prebuilt libwebrtc, the same build the Second Life viewer ships: `secondlife/3p-webrtc-build`
release `m144.7559.06.22`, pinned by URL and SHA-256 in `CMakeLists.txt` and downloaded once on the first configure.
Nothing of WebRTC is compiled here.

That library is a clang release build against the static C runtime (`/MT`), which cannot be linked into the viewer
(`/MD`, LTCG). It is linked only into `prism_voice.dll`, built the same way, behind a plain C interface
(`src/voice/prism_voice.h`): no WebRTC header, STL type or cross-runtime allocation crosses it. The viewer
delay-loads the DLL and starts it on its own thread (`src/voice.cpp`), so its first load (which can take many seconds
while antivirus software scans it) never holds up the viewer. Without the DLL, voice is reported unavailable.

## How it fits together

- **`prism_voice.dll`** does the media. WebRTC's network, worker and signalling threads; the audio device module,
  wrapped so the microphone is ours to open (it runs while voice is on, so the meters work without a connection, and
  WebRTC cannot stop it or shut the module down); the Settings gain and the level measurement on every 10 ms block
  before WebRTC sees it; WebRTC's echo cancelling, high-pass filter and noise suppression (high), with no automatic
  gain (the second gain controller only as a limiter) so the gain and meter mean what they say; one peer connection
  per voice server with the `SLData` data channel and a microphone track that is off unless you are talking; the SDP
  offer rewritten for Opus 48 kHz stereo (`src/voice/voice_sdp.h`); candidates held until the server's answer is in.
  Everything comes back to the viewer as events.
- **`src/voice_protocol.cpp`** is the text: the LLSD for `ProvisionVoiceAccountRequest` (offer, logout) and
  `VoiceSignalingRequest` (candidates, end of candidates), the JSON on `SLData` (join, position; joins, leaves, power
  and speaking from the server), and which regions to connect to. Unit tested (`voice_protocol`).
- **`src/voice.cpp`** runs the connections each frame: one to your region and one to each neighbour within 100 m of
  you in the eight compass directions; the provisioning and candidate requests on its own HTTP thread; a failed
  connection is closed (with a logout) and made again after a random wait growing to 10 s.
- **The session** asks every region (yours and the neighbours it has a seed for) for the two voice capabilities and
  lists them with their region handles (`Session::voice_regions`).

## Behaviour

- **Push-to-talk:** hold the middle mouse button anywhere in the window. Losing focus, or a release that went to
  another window, lets go. Only your own region's connection sends your voice (the neighbours' servers would send you
  to everyone twice); nothing is sent while teleporting.
- **3D audio:** Linden's server mixes and places everyone's voice for you and sends one stereo stream per region. The
  viewer tells it where you are: your avatar's head (its position plus 1 m) as the speaker, and the camera as the
  listener (the reference viewer's default), held within 50 m of the avatar, in global coordinates, ten times a
  second when they change and always after connecting or a teleport.
- **Other people:** someone appears when the server that carries their voice reports their join, and leaves when it
  reports they left (or its connection closes). Their dot shows above their nameplate; while the server says they are
  speaking, the waves follow its power: three waves at 0.7 and above, drawn red there (the reference viewer's
  "overdriven" step).
- **Where voice is off:** the region's flags (RegionHandshake, `1 << 28` allows voice) and the agent's parcel's flags
  (ParcelProperties `ParcelFlags`, `1 << 29` allows voice) are read for the region you are in. Where either is off,
  every connection closes, push-to-talk does nothing, your dot is hidden, the chat bar's microphone is greyed and
  struck through ("Voice is turned off here"), and Settings → Voice says whether the region or the parcel turned it
  off. Voice comes back when you walk or teleport somewhere that allows it. A flag not yet received counts as allowed.
- **Parcel voice:** a parcel that allows voice but has `1 << 30` (use the estate's channel) clear keeps voice to
  itself. On it there is one connection, to your region, provisioned with the parcel's `parcel_local_id`, and no
  neighbours. Walking on or off such a parcel closes the old channel before the new one opens. Flags not yet
  received count as the region's channel.
- **Volume:** other people's voices play at Settings → Audio's master volume times its voice volume, on the speakers
  chosen in Settings → Voice. The slider at the foot of a person's right-click menu, there while they are in voice,
  turns them up or down: 0 to 200 %, 100 % being normal. That is the reference viewer's range (its 0 to 1 with 0.5
  normal, sent as `ug` = 0 to 220). The server applies it. Kept per account and sent again whenever they join.
- **Settings → General → Voice:** voice on or off, microphone and speakers (Windows default, or a named device; an
  unplugged device stays chosen and Windows' default is used until it returns), microphone gain from −12 to +24 dB,
  and the level meter. The meter's zones: normal speech −24 to −12 dBFS (green band), loud −12 to −6 (yellow), too
  loud above −6 or clipping (red); the bar takes the colour of the zone it reaches, a mark holds the loudest point
  for 1.5 s, and a note below says where your voice should sit. The status line says when you are connected.
- **Chat bar:** the microphone shows while voice is on; green while talking, red while clipping, with up to three
  waves for your level.

The meter maps RMS to 0 at −60 dBFS and below, 1 at full scale; it rises at once and falls with a 0.12 s time
constant. Your waves light from 0.3 (−42 dBFS): one by 0.5, two by 0.7, three by 0.9. Clipping (a sample within
0.1 dB of full scale) holds red for 0.6 s. The images are drawn by `tools/make_voice_icons.py`.

## Diagnostics

`voice.log` in the log folder (`%LOCALAPPDATA%\Prism\logs` packaged, `build\` from the build tree), emptied at each launch: which regions are wanted, every connection step and HTTP
reply, the joins and positions sent, the server's data-channel messages (joins, leaves and the version reply always;
power and speaking for the first 200 per connection), and every 5 s per connection the audio packets and samples
received, the data messages each way, and whether playout is running.

## Not done

- The `ParcelVoiceInfo` event, which can change the parcel's voice after its properties arrive, is not read.
- Checking each region's `VoiceServerType` in its simulator features before connecting (every main-grid region is
  WebRTC now).
- Group, conference and person-to-person calls; estate moderation.
- A compressor on the received mix (planned; WebRTC's render pre-processing hook is where it goes, so the echo
  canceller hears the processed sound).
- Only the main grid's STUN servers (`agni`) are used.

## Verified

- The DLL on its own: devices listed, microphone audio arriving, an offer with the audio and data lines bundled and
  the Opus parameters rewritten, clean shutdown.
- The protocol unit test.
- Not yet in-world: connecting, hearing others, their indicators and positions need a live check.
