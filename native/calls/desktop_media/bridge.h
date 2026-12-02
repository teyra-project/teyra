#ifndef TEYRA_DESKTOP_CALL_MEDIA_H
#define TEYRA_DESKTOP_CALL_MEDIA_H

#include <stdint.h>

#if defined(_WIN32)
#define TC_API __declspec(dllexport)
#else
#define TC_API __attribute__((visibility("default")))
#endif

typedef struct TcCall TcCall;

/* All strings are UTF-8, copied before returning, and NUL terminated. */
enum { TC_ABI = 1, TC_SDP_MAX = 24576, TC_ICE_MAX = 4096, TC_VIDEO_WIDTH = 640, TC_VIDEO_HEIGHT = 360 };
enum { TC_AUDIO = 1, TC_VIDEO = 2, TC_OUTPUTS = 4 };
enum { TC_OFFER = 1, TC_ANSWER, TC_CANDIDATE, TC_END_CANDIDATES, TC_READY, TC_FAILED, TC_DISCONNECTED };
enum { TC_MUTE = 1, TC_CAMERA, TC_NEXT_CAMERA, TC_SELECT_OUTPUT, TC_HOLD };
enum { TC_ERR_NONE, TC_ERR_PROVIDER, TC_ERR_PERMISSION, TC_ERR_DEVICE, TC_ERR_SIGNAL, TC_ERR_TRANSPORT, TC_ERR_CAPACITY };
enum { TC_IS_READY = 1, TC_HAS_CAMERA = 2, TC_CAMERA_ON = 4, TC_REMOTE_VIDEO = 8, TC_MUTED = 16 };

TC_API int teyra_dc_abi(void);
TC_API int teyra_dc_capabilities(void);
TC_API TcCall *teyra_dc_create(int caller);
TC_API int teyra_dc_add_ice(TcCall *call, const char *url, const char *user, const char *password);
TC_API int teyra_dc_start(TcCall *call);
TC_API int teyra_dc_apply(TcCall *call, int kind, int mline, const char *payload);
TC_API int teyra_dc_command(TcCall *call, int kind, int value);
TC_API int teyra_dc_poll(TcCall *call, char *payload, int capacity, int *length, int *mline);
TC_API int teyra_dc_status(TcCall *call, int *problem, int *output, int *output_count);
TC_API int teyra_dc_output(TcCall *call, int index, char *name, int capacity);
TC_API int teyra_dc_frame(TcCall *call, unsigned char *pixels, int capacity);
TC_API void teyra_dc_close(TcCall *call);

#ifdef TEYRA_CALL_MEDIA_TEST
TC_API TcCall *teyra_dc_test_create(int caller);
TC_API unsigned teyra_dc_test_audio_buffers(TcCall *call, int quiet);
TC_API int teyra_dc_test_wait_closed(void);
#endif
#endif
