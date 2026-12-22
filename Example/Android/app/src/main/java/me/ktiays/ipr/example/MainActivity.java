//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

package me.ktiays.ipr.example;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.graphics.Bitmap;
import android.view.PixelCopy;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Choreographer;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import android.widget.Toast;
import java.util.concurrent.CountDownLatch;

public final class MainActivity extends Activity implements SurfaceHolder.Callback, Choreographer.FrameCallback {
    static {
        System.loadLibrary("IPRExample");
    }
    // All model mutation, Vulkan execution and native destruction use this one owning thread.
    // This host does not implement the engine's separate UI-model/scene-commit threading mode.
    private final HandlerThread renderThread = new HandlerThread("IPR Example Renderer");
    private Handler renderHandler;
    private final Handler mainHandler = new Handler(android.os.Looper.getMainLooper());
    private long renderer;
    private boolean verify;
    private int verificationStep;
    // The remaining state belongs exclusively to the Activity thread.
    private boolean attached;
    private boolean resumed;
    private boolean destroyed;
    private boolean frameScheduled;
    private boolean frameInFlight;
    private int surfaceGeneration;
    private int variant;
    private int failedFrames;

    private SurfaceView surfaceView;

    private static native long createRenderer(boolean validation, int scenario, boolean capture);
    private static native byte[] readFrame(long renderer);
    private static native void destroyRenderer(long renderer);
    private static native long acquireSurface(Surface surface);
    private static native boolean attachSurface(long renderer, long window);
    private static native void detachSurface(long renderer);
    private static native boolean resizeSurface(long renderer);
    private static native boolean render(long renderer, int variant);
    private static native boolean verifyRenderer(long renderer, int step);

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        if (getIntent().getBooleanExtra("portrait", false)) {
            // Pixel fixtures use fixed portrait coordinates; normal interactive use may rotate.
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
        } else if (getIntent().getBooleanExtra("orientation", false)) {
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
        }
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().getDecorView().setSystemUiVisibility(5894);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        variant = state == null ? 0 : state.getInt("variant", 0);
        final boolean verification = getIntent().getBooleanExtra("verify", false);
        final boolean validation = getIntent().getBooleanExtra("validation", false);
        final int scenario = getIntent().getBooleanExtra("externalcontent", false) ? 26
            : getIntent().getBooleanExtra("orientation", false) ? 24
            : getIntent().getBooleanExtra("texturebatches", false) ? 18
            : getIntent().getBooleanExtra("batching", false) ? 17
            : 0;
        renderThread.start();
        renderHandler = new Handler(renderThread.getLooper());
        renderHandler.post(() -> {
            renderer = createRenderer(validation, scenario, getIntent().getBooleanExtra("capturerender", false));
            if (renderer == 0) {
                throw new IllegalStateException("Failed to create Vulkan renderer");
            }
            verify = verification && scenario == 0;
            if (scenario == 0 && !BitmapFixtures.configure(renderer, getAssets(), verification)) {
                throw new IllegalStateException("Android Bitmap source checks failed");
            }
        });
        SurfaceView view = new SurfaceView(this);
        surfaceView = view;
        view.getHolder().addCallback(this);
        view.setOnTouchListener((target, event) -> {
            if (event.getAction() == MotionEvent.ACTION_UP) {
                variant = 1 - variant;
                target.performClick();
                scheduleFrame();
            }
            return true;
        });
        setContentView(view);
    }

    private void scheduleFrame() {
        if (!destroyed && resumed && attached && !frameScheduled && !frameInFlight) {
            frameScheduled = true;
            Choreographer.getInstance().postFrameCallback(this);
        }
    }

    @Override public void doFrame(long time) {
        frameScheduled = false;
        if (!resumed || !attached || destroyed || frameInFlight) {
            return;
        }
        frameInFlight = true;
        final int generation = surfaceGeneration;
        final int requestedVariant = variant;
        renderHandler.post(() -> {
            final boolean rendered = render(renderer, requestedVariant);
            if (rendered && getIntent().getBooleanExtra("capturerender", false)) {
                saveRenderedFrame(requestedVariant);
            }
            boolean contractsPassed = true;
            if (rendered && verify) {
                contractsPassed = verifyRenderer(renderer, verificationStep);
                if (!contractsPassed || ++verificationStep == 10) {
                    verify = false;
                }
            }
            final boolean passed = contractsPassed;
            final boolean verifying = verify;
            mainHandler.post(() -> {
                frameInFlight = false;
                if (destroyed) {
                    return;
                }
                if (generation != surfaceGeneration) {
                    scheduleFrame();
                    return;
                }
                if (!rendered) {
                    if (++failedFrames < 3) {
                        scheduleFrame();
                    } else {
                        Toast.makeText(this, "IPR frame failed; see IPR diagnostics", Toast.LENGTH_LONG).show();
                    }
                    return;
                }
                failedFrames = 0;
                if (getIntent().getBooleanExtra("capturebuffer", false)) {
                    captureBuffer(requestedVariant, 0);
                }
                if (!passed) {
                    Toast.makeText(this, "IPR contract checks failed; see diagnostics", Toast.LENGTH_LONG).show();
                } else if (verifying || requestedVariant != variant) {
                    scheduleFrame();
                }
            });
        });
    }

    private void saveRenderedFrame(int capturedVariant) {
        byte[] pixels = readFrame(renderer);
        if (pixels == null || pixels.length < 8) {
            return;
        }
        java.nio.ByteBuffer header = java.nio.ByteBuffer.wrap(pixels).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        int width = header.getInt();
        int height = header.getInt();
        File destination = new File(getFilesDir(), "gpu-" + width + "x" + height + "-" + capturedVariant + ".rgba");
        File temporary = new File(destination.getPath() + ".tmp");
        try {
            try (FileOutputStream stream = new FileOutputStream(temporary)) {
                stream.write(pixels);
            }
            if (!temporary.renameTo(destination)) {
                throw new IOException("GPU frame capture replacement failed");
            }
        } catch (IOException error) {
            mainHandler.post(() -> Toast.makeText(this, error.getMessage(), Toast.LENGTH_LONG).show());
        }
    }

    // Opt-in diagnostic capture of the Surface buffer, before display composition.
    // This is not a frame acknowledgement and does not replace lifecycle verification.
    private void captureBuffer(int capturedVariant, int attempt) {
        if (destroyed || !attached || !surfaceView.getHolder().getSurface().isValid()) {
            return;
        }
        final int width = surfaceView.getHolder().getSurfaceFrame().width();
        final int height = surfaceView.getHolder().getSurfaceFrame().height();
        if (width <= 0 || height <= 0) {
            return;
        }
        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        PixelCopy.request(surfaceView.getHolder().getSurface(), bitmap, result -> {
            try {
                try (FileOutputStream status = new FileOutputStream(new File(getFilesDir(), "buffer-status.txt"))) {
                    status.write(("result=" + result + " size=" + width + "x" + height + " variant=" + capturedVariant).getBytes(java.nio.charset.StandardCharsets.UTF_8));
                }
                if (result == PixelCopy.SUCCESS) {
                    File destination = new File(getFilesDir(), "buffer-" + width + "x" + height + "-" + capturedVariant + ".png");
                    File temporary = new File(destination.getPath() + ".tmp");
                    try (FileOutputStream stream = new FileOutputStream(temporary)) {
                        if (!bitmap.compress(Bitmap.CompressFormat.PNG, 100, stream)) {
                            throw new IOException("Surface buffer PNG encoding failed");
                        }
                    }
                    if (!temporary.renameTo(destination)) {
                        throw new IOException("Surface buffer capture replacement failed");
                    }
                } else if ((result == PixelCopy.ERROR_SOURCE_NO_DATA || result == PixelCopy.ERROR_TIMEOUT) && attempt < 5) {
                    mainHandler.postDelayed(() -> captureBuffer(capturedVariant, attempt + 1), 100);
                } else {
                    mainHandler.post(() -> Toast.makeText(this, "Surface buffer capture failed: " + result, Toast.LENGTH_LONG).show());
                }
            } catch (IOException error) {
                mainHandler.post(() -> Toast.makeText(this, error.getMessage(), Toast.LENGTH_LONG).show());
            } finally {
                bitmap.recycle();
            }
        }, renderHandler);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {
        final int generation = ++surfaceGeneration;
        // Retain the native window while the Java Surface is valid, before queueing attachment.
        final long window = acquireSurface(holder.getSurface());
        renderHandler.post(() -> {
            final boolean success = attachSurface(renderer, window);
            mainHandler.post(() -> {
                if (!destroyed && generation == surfaceGeneration) {
                    attached = success;
                    scheduleFrame();
                }
            });
        });
    }

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        final int generation = surfaceGeneration;
        renderHandler.post(() -> {
            final boolean success = resizeSurface(renderer);
            mainHandler.post(() -> {
                if (!destroyed && generation == surfaceGeneration) {
                    attached = success;
                    scheduleFrame();
                }
            });
        });
    }

    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        ++surfaceGeneration;
        attached = false;
        Choreographer.getInstance().removeFrameCallback(this);
        frameScheduled = false;
        // SurfaceView requires drawing to have stopped before this callback returns. Queue
        // teardown after the current native operation; no renderer call races the owning thread.
        CountDownLatch released = new CountDownLatch(1);
        renderHandler.post(() -> {
            try {
                detachSurface(renderer);
            } finally {
                released.countDown();
            }
        });
        boolean interrupted = false;
        for (;;) {
            try {
                released.await();
                break;
            } catch (InterruptedException exception) {
                interrupted = true;
            }
        }
        if (interrupted) {
            Thread.currentThread().interrupt();
        }
    }

    @Override protected void onResume() {
        super.onResume();
        resumed = true;
        scheduleFrame();
    }

    @Override protected void onPause() {
        resumed = false;
        Choreographer.getInstance().removeFrameCallback(this);
        frameScheduled = false;
        super.onPause();
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        state.putInt("variant", variant);
        super.onSaveInstanceState(state);
    }

    @Override protected void onDestroy() {
        destroyed = true;
        Choreographer.getInstance().removeFrameCallback(this);
        renderHandler.post(() -> {
            destroyRenderer(renderer);
            renderer = 0;
            renderThread.quitSafely();
        });
        super.onDestroy();
    }
}
