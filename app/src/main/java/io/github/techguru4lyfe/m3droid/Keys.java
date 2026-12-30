package io.github.techguru4lyfe.m3droid;

import java.util.HashMap;
import java.util.Map;

/** Linux key codes used by m3's qwerty.kl, plus a character to key mapping. */
final class Keys {
    static final int CALL = 231, END = 107, HOME = 102, BACK = 158, MENU = 229, UP = 103, DOWN = 108,
            LEFT = 105, RIGHT = 106, CENTER = 232, DEL = 14, ENTER = 28, SHIFT = 42, ALT = 56;
    private static final Map<String, Integer> SKIN = new HashMap<>();
    private static final Map<Character, Integer> CH = new HashMap<>(); // code | modifier << 16

    static {
        String rows = "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'\0\0\\zxcvbnm,./";
        for (int i = 0; i < rows.length(); i++) if (rows.charAt(i) != 0) CH.put(rows.charAt(i), i + 2);
        for (char c = 'a'; c <= 'z'; c++) CH.put((char) (c - 32), CH.get(c) | SHIFT << 16);
        String s = "!1@2#3$4%5^6&7*8(9)0_-+={[}]:;\"'?/|\\";
        for (int i = 0; i < s.length(); i += 2) CH.put(s.charAt(i), CH.get(s.charAt(i + 1)) | SHIFT << 16);
        CH.put('<', 48 | ALT << 16);
        CH.put('>', 49 | ALT << 16);
        CH.put('`', 399);
        CH.put('~', 399 | SHIFT << 16);
        CH.put(' ', 57);
        CH.put('\n', ENTER);
        CH.put('\t', 15);
        // m3's key map has no Turkish letters: send the closest plain one
        String tr = "çcğgıiöoşsüuâaîiûuÇCĞGİIÖOŞSÜU";
        for (int i = 0; i < tr.length(); i += 2) CH.put(tr.charAt(i), CH.get(tr.charAt(i + 1)));

        Object[] k = {"soft-left", MENU, "home", HOME, "back", BACK, "dpad-up", UP, "dpad-down", DOWN, "dpad-left", LEFT,
                "dpad-right", RIGHT, "dpad-center", CENTER, "phone-dial", CALL, "phone-hangup", END, "power", 116,
                "volume-up", 115, "volume-down", 114, "DEL", DEL, "CAP", SHIFT, "CAP2", SHIFT, "PERIOD", 52, "ENTER", ENTER,
                "ALT", ALT, "ALT2", ALT, "SYM", 127, "AT", 215, "SPACE", 57, "SLASH", 53, "COMMA", 51};
        for (int i = 0; i < k.length; i += 2) SKIN.put((String) k[i], (Integer) k[i + 1]);
    }

    private Keys() {}

    static int forSkin(String name) {
        Integer v = SKIN.get(name);
        if (v == null && name.length() == 1) v = CH.get(name.charAt(0));
        return v == null ? 0 : v;
    }

    static int forChar(char c) {
        Integer v = CH.get(c);
        return v == null ? 0 : v;
    }
}
