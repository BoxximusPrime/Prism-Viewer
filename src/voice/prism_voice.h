#pragma once
// prism_voice.dll: Second Life voice over libwebrtc (doc/voice.md, doc/voice-protocol.md). Linden's prebuilt
// libwebrtc is a release build against the static C runtime, so it lives in this DLL behind a plain C interface;
// the viewer never sees a WebRTC header, an STL type from the other runtime, or memory allocated on the other side.
//
// The DLL does the media: the microphone, echo cancelling and noise suppression, peer connections, the data
// channel and playout. The viewer does the signalling (HTTP to the region's capabilities) and decides which
// connections exist, and learns what happened from prism_voice_next_event.
#include <stdint.h>
#ifdef PRISM_VOICE_BUILD
#define PRISM_VOICE_API extern "C" __declspec(dllexport)
#else
#define PRISM_VOICE_API extern "C" __declspec(dllimport)
#endif

typedef struct PrismVoice PrismVoice;
enum PrismVoiceDeviceKind { prism_voice_input=0, prism_voice_output=1 };
// The microphone since the last read. rms and peak are linear, 0..1 of full scale, after the input gain.
typedef struct PrismVoiceInput {
    float rms;            // over the last 50 ms
    float peak;           // the largest sample since the last read
    uint32_t clipped;     // counts 10 ms blocks with a sample at full scale, never reset
    uint32_t blocks;      // counts 10 ms blocks captured, never reset; unchanged means no audio is arriving
    int32_t capturing;    // the microphone is open and recording
} PrismVoiceInput;

// What a connection reports. Strings are UTF-8 and stay valid until the next prism_voice_next_event call.
enum PrismVoiceEventKind {
    prism_voice_offer=1,           // text: the SDP offer, ready to send to the region (already rewritten for SL)
    prism_voice_answer_applied=2,  // the server's answer was accepted; candidates may now be sent
    prism_voice_candidate=3,       // text: one ICE candidate in Second Life's form; mid and mline say where
    prism_voice_candidates_done=4, // ICE gathering finished
    prism_voice_connected=5,       // media is flowing
    prism_voice_data_open=6,       // the SLData channel is open
    prism_voice_data=7,            // text: a JSON message from the voice server
    prism_voice_failed=8,          // text: why. The connection is dead; close it and make a new one.
    prism_voice_closed=9,          // the connection is gone and its id is free
    prism_voice_log=10             // text: a diagnostic line (state changes, and every 5 s the audio received and played)
};
typedef struct PrismVoiceEvent {
    int32_t kind, connection, mline;
    const char* mid;
    const char* text;
} PrismVoiceEvent;

// Null when no audio device module could be made. Every call below accepts a null voice and does nothing.
PRISM_VOICE_API PrismVoice* prism_voice_create(void);
PRISM_VOICE_API void prism_voice_destroy(PrismVoice* voice);
// The device lists, read again when Windows reports a change. The revision goes up each time they change.
PRISM_VOICE_API uint32_t prism_voice_device_revision(PrismVoice* voice);
PRISM_VOICE_API int prism_voice_device_count(PrismVoice* voice, int kind);
// Copies one device's name and id (UTF-8, null terminated, cut to fit). False past the end of the list.
PRISM_VOICE_API int prism_voice_device(PrismVoice* voice, int kind, int index, char* name, int name_size, char* id, int id_size);
// Chooses the devices by id; empty or null is the system's default communication device.
PRISM_VOICE_API void prism_voice_set_input_device(PrismVoice* voice, const char* id);
PRISM_VOICE_API void prism_voice_set_output_device(PrismVoice* voice, const char* id);
// Opens (1) or closes (0) the microphone. Opening and closing happen on the voice thread; this returns at once.
PRISM_VOICE_API void prism_voice_set_capture(PrismVoice* voice, int open);
// Multiplies the microphone's samples before they are measured, processed and sent; 1 leaves them as captured.
PRISM_VOICE_API void prism_voice_set_input_gain(PrismVoice* voice, float gain);
PRISM_VOICE_API void prism_voice_read_input(PrismVoice* voice, PrismVoiceInput* out);
// The last device failure in words (UTF-8), or empty. Returns its length.
PRISM_VOICE_API int prism_voice_last_error(PrismVoice* voice, char* text, int size);

// Starts a connection: a peer connection with the SLData channel and a muted microphone track, whose offer
// arrives as an event. stun_servers is a list of "stun:host:port" URLs separated by newlines. Returns its id (>0).
PRISM_VOICE_API int prism_voice_open(PrismVoice* voice, const char* stun_servers);
// The server's SDP answer, from the provisioning reply.
PRISM_VOICE_API void prism_voice_answer(PrismVoice* voice, int connection, const char* sdp);
// Sends a JSON text message on the SLData channel (dropped if it is not open).
PRISM_VOICE_API void prism_voice_send(PrismVoice* voice, int connection, const char* json);
// Whether this connection sends the microphone (push-to-talk, and only on the primary region's connection).
PRISM_VOICE_API void prism_voice_set_sending(PrismVoice* voice, int connection, int enabled);
// Closes a connection; prism_voice_closed follows.
PRISM_VOICE_API void prism_voice_close(PrismVoice* voice, int connection);
// The volume of everything received, 0..1, on every connection now and later.
PRISM_VOICE_API void prism_voice_set_output_volume(PrismVoice* voice, float volume);
// The next event, or 0 when there is none.
PRISM_VOICE_API int prism_voice_next_event(PrismVoice* voice, PrismVoiceEvent* event);
