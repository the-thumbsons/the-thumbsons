# ANGLE: OpenGL ES on Metal

Springfield draws through ANGLE's `libEGL.dylib` and `libGLESv2.dylib`. They aren't in the repo, because they're
another project's binaries. Copy them into this folder before building the app.

The tested copies came from an Electron app on the build Mac, Visual Studio Code:

    /Applications/Visual Studio Code.app/Contents/Frameworks/Electron Framework.framework/Versions/A/Libraries/

Any recent arm64 ANGLE build with the Metal backend should work. Chromium and Electron ship one, and ANGLE is
BSD-3-Clause. SHA-256 of the tested copies:

    efae658c3fbfc76dde52b9745b6da6b904bf95e37ed022f091ba4c36bd958d1f  libEGL.dylib
    06e6b74b1f98c41d289879d3f122b75cf2d8cfb25744c80f8986b77fd7022a4d  libGLESv2.dylib
