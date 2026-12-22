//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

package me.ktiays.ipr.example;

import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.ColorSpace;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;

final class BitmapFixtures {
    private static native boolean setBitmap(long renderer, Bitmap bitmap, int slot);
    private static native boolean verifyRejectedBitmap(Bitmap bitmap);

    static boolean configure(long renderer, AssetManager assets, boolean verify) {
        try {
            for (int slot = 0; slot < 2; ++slot) {
                BitmapFactory.Options options = new BitmapFactory.Options();
                options.inScaled = false;
                options.inMutable = true;
                options.inPreferredConfig = Bitmap.Config.ARGB_8888;
                options.inPremultiplied = slot == 0;
                options.inPreferredColorSpace = ColorSpace.get(ColorSpace.Named.SRGB);
                try (InputStream stream = assets.open("bitmap-fixture.png")) {
                    Bitmap bitmap = BitmapFactory.decodeStream(stream, null, options);
                    if (bitmap == null) {
                        return false;
                    }
                    boolean captured = setBitmap(renderer, bitmap, slot);
                    bitmap.eraseColor(0xff000000);
                    bitmap.recycle();
                    if (!captured) {
                        return false;
                    }
                }
            }
            // An odd width also exercises row padding on implementations that align RGB565 rows.
            Bitmap packed = Bitmap.createBitmap(3, 2, Bitmap.Config.RGB_565);
            packed.setPixels(new int[] {0xffff0000, 0xff00ff00, 0xff0000ff,
                0xff0000ff, 0xff00ff00, 0xffff0000}, 0, 3, 0, 0, 3, 2);
            boolean captured = setBitmap(renderer, packed, 2);
            packed.eraseColor(0xffffffff);
            packed.recycle();
            if (!captured) {
                return false;
            }
            Bitmap alpha = Bitmap.createBitmap(3, 2, Bitmap.Config.ALPHA_8);
            ByteBuffer alphaBytes = ByteBuffer.allocate(alpha.getRowBytes() * 2);
            for (int index = 0; index < alphaBytes.capacity(); ++index) {
                alphaBytes.put(index, (byte) 127);
            }
            int[] alphaValues = {0, 128, 255, 255, 64, 0};
            for (int row = 0; row < 2; ++row) {
                for (int column = 0; column < 3; ++column) {
                    alphaBytes.put(row * alpha.getRowBytes() + column, (byte) alphaValues[row * 3 + column]);
                }
            }
            alpha.copyPixelsFromBuffer(alphaBytes);
            captured = setBitmap(renderer, alpha, 3);
            alpha.eraseColor(0);
            alpha.recycle();
            if (!captured) {
                return false;
            }
            if (verify) {
                if (!verifyRejectedBitmap(null) || !verifyRejectedBitmap(packed)) {
                    return false;
                }
                Bitmap wide = Bitmap.createBitmap(2, 2, Bitmap.Config.ARGB_8888, true,
                    ColorSpace.get(ColorSpace.Named.DISPLAY_P3));
                Bitmap floating = Bitmap.createBitmap(2, 2, Bitmap.Config.RGBA_F16);
                Bitmap software = Bitmap.createBitmap(2, 2, Bitmap.Config.ARGB_8888);
                Bitmap hardware = software.copy(Bitmap.Config.HARDWARE, false);
                boolean rejected = verifyRejectedBitmap(wide) && verifyRejectedBitmap(floating)
                    && hardware != null && verifyRejectedBitmap(hardware);
                software.recycle();
                if (hardware != null) {
                    hardware.recycle();
                }
                wide.recycle();
                floating.recycle();
                if (!rejected) {
                    return false;
                }
            }
            return true;
        } catch (IOException exception) {
            return false;
        }
    }
}
