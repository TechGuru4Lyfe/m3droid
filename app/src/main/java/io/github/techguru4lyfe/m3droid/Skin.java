package io.github.techguru4lyfe.m3droid;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

/** Reads the original emulator skins ("layout" + PNG files) from the downloaded SDK. */
final class Skin {
    static final class Button { int key, x, y; Bitmap img; }

    int screenW = 320, screenH = 240, screenX, screenY, width, height;
    Bitmap background;
    final List<Button> buttons = new ArrayList<>();

    static Skin load(File dir, int cropWidth) throws IOException {
        Skin s = new Skin();
        String text = new String(Files.readAllBytes(new File(dir, "layout").toPath()), StandardCharsets.UTF_8);
        String[] t = text.replace("{", " { ").replace("}", " } ").trim().split("\\s+");
        List<String> path = new ArrayList<>();
        Button b = null;
        for (int i = 0; i < t.length; i++) {
            if (t[i].equals("}")) {
                if (path.size() == 2 && b != null && b.key != 0 && b.img != null
                        && (cropWidth == 0 || b.x + b.img.getWidth() <= cropWidth + 4)) s.buttons.add(b);
                if (!path.isEmpty()) path.remove(path.size() - 1);
                b = null;
            } else if (i + 1 < t.length && t[i + 1].equals("{")) {
                path.add(t[i++]);
                if (path.size() == 2 && path.get(0).equals("button")) {
                    b = new Button();
                    b.key = Keys.forSkin(path.get(1));
                }
            } else if (i + 1 < t.length) {
                String k = t[i], v = t[++i];
                String top = path.isEmpty() ? "" : path.get(0);
                if (top.equals("display")) {
                    int n = Integer.parseInt(v);
                    switch (k) {
                        case "width": s.screenW = n; break;
                        case "height": s.screenH = n; break;
                        case "x": s.screenX = n; break;
                        case "y": s.screenY = n; break;
                    }
                } else if (top.equals("background") && k.equals("image")) {
                    s.background = BitmapFactory.decodeFile(new File(dir, v).getPath());
                } else if (b != null) {
                    if (k.equals("image")) b.img = BitmapFactory.decodeFile(new File(dir, v).getPath());
                    else if (k.equals("x")) b.x = Integer.parseInt(v);
                    else if (k.equals("y")) b.y = Integer.parseInt(v);
                }
            }
        }
        if (s.background == null) throw new IOException("skin without background");
        s.width = cropWidth > 0 ? Math.min(cropWidth, s.background.getWidth()) : s.background.getWidth();
        s.height = s.background.getHeight();
        return s;
    }
}
