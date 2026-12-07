package org.openscbw.android;

import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

/** A single streaming mixer retains channel priorities and stereo panning. */
final class NativeAudio implements AutoCloseable {
  private volatile boolean running = true;
  private final Thread thread;
  private volatile AudioTrack track;
  private final AudioManager manager;
  /** AudioFocusRequest on API 26+, null on older releases. */
  private final Object focusRequest;
  private final Runnable focusChanged;
  private final AudioManager.OnAudioFocusChangeListener focusListener = this::focus;
  private volatile boolean foreground, focused;

  NativeAudio(Context context, Runnable focusChanged) {
    this.focusChanged = focusChanged;
    manager = (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
    Object request = null;
    if (Build.VERSION.SDK_INT >= 26 && manager != null)
      request = Api26.createFocusRequest(this::focus);
    focusRequest = request;
    thread = new Thread(this::output, "StarDroid audio");
    thread.start();
  }

  private void output() {
    android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_AUDIO);
    try {
      int rate = 48000;
      int min = AudioTrack.getMinBufferSize(
          rate, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
      int bufferSize = Math.max(min, 8192);
      // Per-stream AudioAttributes/AudioFormat builders need Lollipop;
      // AudioTrack.Builder itself needs Marshmallow. KitKat uses the legacy
      // constructor, which is still fully supported by AudioTrack.
      if (Build.VERSION.SDK_INT >= 23) track = Api23.createTrack(rate, bufferSize);
      else
        track = new AudioTrack(AudioManager.STREAM_MUSIC, rate, AudioFormat.CHANNEL_OUT_STEREO,
            AudioFormat.ENCODING_PCM_16BIT, bufferSize, AudioTrack.MODE_STREAM);
      short[] buffer = new short[2048];
      outputVolume();
      track.play();
      while (running) {
        NativeBridge.mix(buffer, rate);
        int at = 0;
        while (running && at < buffer.length) {
          int n = writeBuffer(buffer, at, buffer.length - at);
          if (n < 0) throw new IllegalStateException("Audio output " + n);
          if (n == 0) {Thread.sleep(2); continue;}
          at += n;
        }
      }
    } catch (Exception e) {
      android.util.Log.e("StarDroid", "Native audio output", e);
    } finally {
      AudioTrack t = track;
      track = null;
      if (t != null) {
        try {
          t.stop();
        } catch (Exception ignored) {
        }
        t.release();
      }
    }
  }

  private int writeBuffer(short[] buffer, int offset, int length) {
    if (Build.VERSION.SDK_INT >= 23)
      return Api23.write(track, buffer, offset, length);
    return track.write(buffer, offset, length);
  }

  boolean canPlay() { return running && foreground && focused; }

  void focus(int change) {
    focused = change == AudioManager.AUDIOFOCUS_GAIN && foreground;
    outputVolume();
    focusChanged.run();
  }

  private void outputVolume() {
    AudioTrack t = track;
    if (t != null) try {
      if (Build.VERSION.SDK_INT >= 21) t.setVolume(canPlay() ? 1 : 0);
      else {
        float level = canPlay() ? 1f : 0f;
        t.setStereoVolume(level, level);
      }
    } catch (IllegalStateException ignored) {}
  }

  void foreground(boolean value) {
    foreground = value;
    if (value && running) {
      if (manager == null) focused = false;
      else if (Build.VERSION.SDK_INT >= 26 && focusRequest != null)
        focused = Api26.request(manager, focusRequest);
      else
        focused = manager.requestAudioFocus(focusListener, AudioManager.STREAM_MUSIC,
            AudioManager.AUDIOFOCUS_GAIN) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
    } else {
      focused = false;
      if (manager != null) {
        if (Build.VERSION.SDK_INT >= 26 && focusRequest != null)
          Api26.abandon(manager, focusRequest);
        else manager.abandonAudioFocus(focusListener);
      }
    }
    outputVolume();
    focusChanged.run();
  }

  public void close() {
    running = false;
    foreground(false);
    AudioTrack t = track;
    if (t != null)
      try {
        t.pause();
        t.flush();
      } catch (Exception ignored) {
      }
    try {
      thread.join(1200);
    } catch (InterruptedException e) {
      Thread.currentThread().interrupt();
    }
  }

  @android.annotation.TargetApi(23)
  private static final class Api23 {
    static AudioTrack createTrack(int rate, int bufferSize) {
      AudioAttributes attributes = new AudioAttributes.Builder()
          .setUsage(AudioAttributes.USAGE_GAME)
          .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
          .build();
      AudioTrack.Builder builder = new AudioTrack.Builder()
          .setAudioAttributes(attributes)
          .setAudioFormat(new AudioFormat.Builder()
              .setSampleRate(rate)
              .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
              .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
              .build())
          .setTransferMode(AudioTrack.MODE_STREAM)
          .setBufferSizeInBytes(bufferSize);
      if (Build.VERSION.SDK_INT >= 26) Api26.setLowLatency(builder);
      return builder.build();
    }

    static int write(AudioTrack track, short[] buffer, int offset, int length) {
      return track.write(buffer, offset, length, AudioTrack.WRITE_BLOCKING);
    }
  }

  @android.annotation.TargetApi(26)
  private static final class Api26 {
    static Object createFocusRequest(AudioManager.OnAudioFocusChangeListener listener) {
      AudioAttributes attributes = new AudioAttributes.Builder()
          .setUsage(AudioAttributes.USAGE_GAME)
          .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
          .build();
      return new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
          .setAudioAttributes(attributes)
          .setAcceptsDelayedFocusGain(true)
          .setWillPauseWhenDucked(true)
          .setOnAudioFocusChangeListener(listener, new Handler(Looper.getMainLooper()))
          .build();
    }

    static boolean request(AudioManager manager, Object request) {
      return manager.requestAudioFocus((AudioFocusRequest) request)
          == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
    }

    static void abandon(AudioManager manager, Object request) {
      manager.abandonAudioFocusRequest((AudioFocusRequest) request);
    }

    static void setLowLatency(AudioTrack.Builder builder) {
      builder.setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY);
    }
  }
}
