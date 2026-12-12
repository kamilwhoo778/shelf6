QR Code generator library (C), by Project Nayuki. MIT License (see the top of qrcodegen.h).
https://github.com/nayuki/QR-Code-generator, commit 3c6d0b3cefb4e049dc337e82237c9644399716a8.
Unchanged except that qrcodegen.c defines NDEBUG first, so its assert() calls compile out.
Debrid Manager (the title) draws the sign-in QR code with it (core/qr.cpp). Copied from RecompStore's app/src/qr/.
The licence text is in LICENSE.txt (the MIT notice from the top of qrcodegen.h).
