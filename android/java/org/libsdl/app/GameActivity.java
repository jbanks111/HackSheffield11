package org.libsdl.app;

import android.os.Bundle;

// Our app's Activity: SDL's activity plus the USB link.
public class GameActivity extends SDLActivity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState); // loads libSDL3.so and libmain.so
        UsbLink.start(this);
    }

    @Override
    protected void onDestroy() {
        UsbLink.stop();
        super.onDestroy();
    }
}
