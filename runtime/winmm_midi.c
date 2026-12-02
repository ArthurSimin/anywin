/* winmm: MIDI input, output and streams. No MIDI device is exposed: both device counts are 0,
 * opening fails the way it does on a machine without MIDI hardware (BADDEVICEID, NODRIVER for the
 * MIDI mapper), and since no handle can exist every handle operation answers INVALHANDLE. */
#include "aw.h"
#include "k32.h"

#define MMSYSERR_NOERROR 0
#define MMSYSERR_BADDEVICEID 2
#define MMSYSERR_INVALHANDLE 5
#define MMSYSERR_NODRIVER 6
#define MMSYSERR_BADERRNUM 9
#define MMSYSERR_INVALPARAM 11
#define MIDI_MAPPER 0xFFFFFFFFu

static UINT open_failure(UINT id) { return id == MIDI_MAPPER ? MMSYSERR_NODRIVER : MMSYSERR_BADDEVICEID; }

API(winmm, UINT, midiInGetNumDevs, (void)) { return 0; }
API(winmm, UINT, midiOutGetNumDevs, (void)) { return 0; }

API(winmm, UINT, midiInGetDevCapsA, (UINT_PTR id, void *caps, UINT cb))
{
    (void)caps; (void)cb;
    return open_failure((UINT)id);
}
API(winmm, UINT, midiOutGetDevCapsA, (UINT_PTR id, void *caps, UINT cb))
{
    (void)caps; (void)cb;
    return open_failure((UINT)id);
}

API(winmm, UINT, midiInOpen, (HANDLE *ph, UINT id, DWORD_PTR cb, DWORD_PTR inst, DWORD flags))
{
    (void)cb; (void)inst; (void)flags;
    if (ph)
        *ph = NULL;
    return open_failure(id);
}
API(winmm, UINT, midiOutOpen, (HANDLE *ph, UINT id, DWORD_PTR cb, DWORD_PTR inst, DWORD flags))
{
    (void)cb; (void)inst; (void)flags;
    if (ph)
        *ph = NULL;
    return open_failure(id);
}
API(winmm, UINT, midiStreamOpen, (HANDLE *ph, UINT *pid, DWORD n, DWORD_PTR cb, DWORD_PTR inst, DWORD flags))
{
    (void)n; (void)cb; (void)inst; (void)flags;
    if (ph)
        *ph = NULL;
    return open_failure(pid ? *pid : 0);
}

#define NO_HANDLE_API(name, args)                                                                          \
    API(winmm, UINT, name, args) { return MMSYSERR_INVALHANDLE; }

NO_HANDLE_API(midiInClose, (HANDLE h))
NO_HANDLE_API(midiInReset, (HANDLE h))
NO_HANDLE_API(midiInStart, (HANDLE h))
NO_HANDLE_API(midiInStop, (HANDLE h))
NO_HANDLE_API(midiInAddBuffer, (HANDLE h, void *hdr, UINT cb))
NO_HANDLE_API(midiInPrepareHeader, (HANDLE h, void *hdr, UINT cb))
NO_HANDLE_API(midiInUnprepareHeader, (HANDLE h, void *hdr, UINT cb))
NO_HANDLE_API(midiOutClose, (HANDLE h))
NO_HANDLE_API(midiOutShortMsg, (HANDLE h, DWORD msg))
NO_HANDLE_API(midiOutLongMsg, (HANDLE h, void *hdr, UINT cb))
NO_HANDLE_API(midiOutSetVolume, (HANDLE h, DWORD vol))
NO_HANDLE_API(midiOutPrepareHeader, (HANDLE h, void *hdr, UINT cb))
NO_HANDLE_API(midiOutUnprepareHeader, (HANDLE h, void *hdr, UINT cb))
NO_HANDLE_API(midiStreamClose, (HANDLE h))
NO_HANDLE_API(midiStreamOut, (HANDLE h, void *hdr, UINT cb))
NO_HANDLE_API(midiStreamPause, (HANDLE h))
NO_HANDLE_API(midiStreamRestart, (HANDLE h))
NO_HANDLE_API(midiStreamStop, (HANDLE h))
NO_HANDLE_API(midiStreamPosition, (HANDLE h, void *mmt, UINT cb))
NO_HANDLE_API(midiStreamProperty, (HANDLE h, BYTE *prop, DWORD flags))

static const struct { UINT code; const char *text; } mm_errors[] = {
    {0, "The specified command was carried out."},
    {1, "Undefined external error."},
    {2, "A device ID has been used that is out of range for your system."},
    {3, "The driver was not enabled."},
    {4, "The specified device is already in use. Wait until it is free, and then try again."},
    {5, "The specified device handle is invalid."},
    {6, "There is no driver installed on your system !"},
    {7, "Not enough memory available for this task. Quit one or more applications to increase available memory, "
        "and then try again."},
    {8, "This function is not supported. Use the Capabilities function to determine which functions and messages "
        "the driver supports."},
    {9, "An error number was specified that is not defined in the system."},
    {10, "An invalid flag was passed."},
    {11, "An invalid parameter was passed."},
    {64, "The MIDI header was not prepared. Use the Prepare function to prepare the header, and then try again."},
    {65, "Cannot perform this operation while media data is still playing. Reset the device, or wait until the "
         "data is finished playing."},
    {66, "A MIDI map was not found. There may be a problem with the driver, or the MIDI mapper may not be "
         "installed."},
    {67, "The port is transmitting data to the device. Wait until the data has been transmitted, and then try "
         "again."},
    {68, "The current MIDI Mapper setup refers to a MIDI device that is not installed on the system. Use MIDI "
         "Mapper to edit the setup."},
    {69, "The current MIDI setup is damaged. Copy the original MIDIMAP.CFG file to the Windows SYSTEM directory, "
         "and then try again."},
};

static UINT error_text(UINT err, char *buf, UINT cch)
{
    if (!buf || !cch)
        return MMSYSERR_INVALPARAM;
    for (size_t i = 0; i < sizeof mm_errors / sizeof *mm_errors; i++)
        if (mm_errors[i].code == err) {
            snprintf(buf, cch, "%s", mm_errors[i].text);
            return MMSYSERR_NOERROR;
        }
    buf[0] = 0;
    return MMSYSERR_BADERRNUM;
}

API(winmm, UINT, midiInGetErrorTextA, (UINT err, char *buf, UINT cch)) { return error_text(err, buf, cch); }
API(winmm, UINT, midiOutGetErrorTextA, (UINT err, char *buf, UINT cch)) { return error_text(err, buf, cch); }
