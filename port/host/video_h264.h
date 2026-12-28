#ifndef PSP2I_VIDEO_H264_H
#define PSP2I_VIDEO_H264_H

/* Movies (sceMpeg's H.264 video) through FFmpeg's H.264 decoder in psp2i_atrac.dll,
 * found next to the exe. Returns 0 when movies will play, -1 when they stay black. */
int video_h264_init(const char *exedir);

#endif
