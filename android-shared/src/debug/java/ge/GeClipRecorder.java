// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

package ge;

import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.util.Log;

import java.nio.ByteBuffer;

/**
 * Development-only video for "take a video ten seconds" in play-test commentary
 * (src/commentary_clip_android.cpp): the device's own H.264 encoder and MP4
 * writer, fed the game's frames as I420. One clip at a time, and every call
 * from the one native thread that films it.
 *
 * Each call answers "" when it worked, and otherwise why it did not.
 *
 * This class lives in the debug source set, so a release build has no such
 * code; tools/check_android_release_clean.py fails a release artifact that
 * carries it.
 */
public final class GeClipRecorder {
    private GeClipRecorder() {}

    private static final String TAG = "ge.commentary.clip";
    private static final String MIME = "video/avc";
    // How long one call waits for the encoder: a frame it cannot take in this
    // long is a failure, not a stall of the thread that films.
    private static final long STEP_US = 10_000;
    private static final long FRAME_WAIT_MS = 2_000;
    private static final long END_WAIT_MS = 5_000;

    private static MediaCodec codec;
    private static MediaMuxer muxer;
    private static final MediaCodec.BufferInfo INFO = new MediaCodec.BufferInfo();
    private static int track = -1;
    private static boolean muxing;
    private static int width, height;
    private static long lastPtsUs;
    private static byte[] row = new byte[0];

    /** Open the encoder for a clip of width by height at path. */
    public static String begin(String path, int w, int h, int fps, int bitrate) {
        abandon();
        try {
            MediaFormat format = MediaFormat.createVideoFormat(MIME, w, h);
            format.setInteger(MediaFormat.KEY_COLOR_FORMAT,
                              MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible);
            format.setInteger(MediaFormat.KEY_BIT_RATE, bitrate);
            format.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
            format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
            codec = MediaCodec.createEncoderByType(MIME);
            codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            codec.start();
            muxer = new MediaMuxer(path, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
            track = -1;
            muxing = false;
            width = w;
            height = h;
            lastPtsUs = 0;
            if (row.length < w) row = new byte[w];
            return "";
        } catch (Exception e) {
            Log.e(TAG, "begin failed", e);
            abandon();
            return "the video encoder would not start (" + e.getClass().getSimpleName() + ")";
        }
    }

    /** One frame: planar I420 of the clip's size, in a direct buffer. */
    public static String frame(ByteBuffer i420, long ptsUs) {
        if (codec == null) return "no video is being made";
        try {
            final long until = System.currentTimeMillis() + FRAME_WAIT_MS;
            int in;
            while ((in = codec.dequeueInputBuffer(STEP_US)) < 0) {
                drain(false);
                if (System.currentTimeMillis() > until) return "the video encoder stopped taking frames";
            }
            final Image image = codec.getInputImage(in);
            if (image == null) return "the video encoder gave no frame to fill";
            fill(image, i420);
            codec.queueInputBuffer(in, 0, width * height * 3 / 2, ptsUs, 0);
            lastPtsUs = ptsUs;
            drain(false);
            return "";
        } catch (Exception e) {
            Log.e(TAG, "frame failed", e);
            return "the video encoder failed (" + e.getClass().getSimpleName() + ")";
        }
    }

    /** Finish the file. */
    public static String end() {
        if (codec == null) return "no video is being made";
        try {
            final long until = System.currentTimeMillis() + END_WAIT_MS;
            int in;
            while ((in = codec.dequeueInputBuffer(STEP_US)) < 0) {
                drain(false);
                if (System.currentTimeMillis() > until) return failed("the video encoder did not finish");
            }
            codec.queueInputBuffer(in, 0, 0, lastPtsUs, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
            while (!drain(true)) {
                if (System.currentTimeMillis() > until) return failed("the video encoder did not finish");
            }
            if (!muxing) return failed("the video encoder wrote nothing");
            muxer.stop();
            release();
            return "";
        } catch (Exception e) {
            Log.e(TAG, "end failed", e);
            return failed("the video could not be finished (" + e.getClass().getSimpleName() + ")");
        }
    }

    /** Give the encoder up; the file, if there is one, is not a video. */
    public static void abandon() {
        release();
    }

    private static String failed(String why) {
        release();
        return why;
    }

    private static void release() {
        try {
            if (codec != null) codec.release();
        } catch (Exception e) {
            Log.w(TAG, "codec release", e);
        }
        try {
            if (muxer != null) muxer.release();
        } catch (Exception e) {
            Log.w(TAG, "muxer release", e);
        }
        codec = null;
        muxer = null;
        muxing = false;
        track = -1;
    }

    // Write what the encoder has ready. True once it has written its last.
    private static boolean drain(boolean toEnd) {
        while (true) {
            final int out = codec.dequeueOutputBuffer(INFO, toEnd ? STEP_US : 0);
            if (out == MediaCodec.INFO_TRY_AGAIN_LATER) return false;
            if (out == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                if (!muxing) {
                    track = muxer.addTrack(codec.getOutputFormat());
                    muxer.start();
                    muxing = true;
                }
                continue;
            }
            if (out < 0) continue;
            // The codec's own header is in the track's format already.
            if ((INFO.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) INFO.size = 0;
            if (INFO.size > 0 && muxing) {
                final ByteBuffer data = codec.getOutputBuffer(out);
                data.position(INFO.offset);
                data.limit(INFO.offset + INFO.size);
                muxer.writeSampleData(track, data, INFO);
            }
            final boolean last = (INFO.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            codec.releaseOutputBuffer(out, false);
            if (last) return true;
        }
    }

    // The encoder lays its three planes out as it likes (rows padded, the two
    // colour planes apart or woven together): each is filled as it says.
    private static void fill(Image image, ByteBuffer i420) {
        final Image.Plane[] planes = image.getPlanes();
        int from = 0;
        for (int p = 0; p < 3; ++p) {
            final int w = p == 0 ? width : width / 2;
            final int h = p == 0 ? height : height / 2;
            final ByteBuffer to = planes[p].getBuffer();
            final int rowStride = planes[p].getRowStride();
            final int pixelStride = planes[p].getPixelStride();
            for (int y = 0; y < h; ++y) {
                i420.position(from + y * w);
                i420.get(row, 0, w);
                final int at = y * rowStride;
                if (pixelStride == 1) {
                    to.position(at);
                    to.put(row, 0, w);
                } else {
                    for (int x = 0; x < w; ++x) to.put(at + x * pixelStride, row[x]);
                }
            }
            from += w * h;
        }
    }
}
