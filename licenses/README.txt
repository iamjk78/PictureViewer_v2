PictureViewer - third-party components and licences
====================================================

PictureViewer itself is released under the MIT licence (see the LICENSE file
in the root of the repository).

The application is built with and distributed together with the following
third-party components. Their licence texts are in this directory.

Qt 6 (Core, Gui, Widgets, Concurrent, Network, Sql, Multimedia,
MultimediaWidgets, Pdf)
  Licence: GNU Lesser General Public License version 3 (LGPL-3.0).
  The LGPL-3.0 refers to the GNU General Public License version 3 (GPL-3.0)
  for its additional permissions, so both texts are included.
  Licence texts: LGPL-3.0.txt, GPL-3.0.txt
  Source code: https://download.qt.io/

FFmpeg 9.0.2 libraries (used by the Qt Multimedia backend)
  Licence: GNU Lesser General Public License version 2.1 or later
  (LGPL-2.1-or-later).
  Licence text: LGPL-2.1.txt
  Source code: https://ffmpeg.org/download.html and https://download.qt.io/

  The avformat, avutil, swresample and swscale libraries are shipped by Qt
  unmodified. The avcodec library is our own build of the same version (tag
  n9.0.2, commit 946fcce07b6dcd0331c8cc609192aeff5e1924f8 of
  https://github.com/FFmpeg/FFmpeg) with the configuration used by Qt plus
  --enable-libdav1d, and with a small patch that lets AV1 videos fall back to
  the software decoder. The complete build script and the patch are in the
  PictureViewer source code (the tag of the release you are using):
    https://github.com/iamjk78/PictureViewer_v2/blob/main/scripts/build-ffmpeg.sh
    https://github.com/iamjk78/PictureViewer_v2/tree/main/scripts/ffmpeg

dav1d 1.6.0 (AV1 decoder, statically linked into the avcodec library)
  Copyright (c) 2018-2025, VideoLAN and dav1d authors
  Licence: BSD 2-Clause licence (dav1d-BSD-2-Clause.txt).
  Source code: https://code.videolan.org/videolan/dav1d
  (commit fea5342874fecce9020b0580073962b1e4999b15)

zlib 1.4 (statically linked into the avcodec library on Windows)
  Licence: zlib licence. Source code: https://zlib.net/

PDFium (used by Qt PDF)
  Licence: BSD 3-Clause licence (PDFium-BSD-3-Clause.txt). Some PDFium
  components are licensed under the Apache License 2.0 (Apache-2.0.txt).
  Source code: https://pdfium.googlesource.com/pdfium/ and https://download.qt.io/

The application icon (resources/icons/eye_icon.ico) was created by the author
of PictureViewer. It is not a third-party work.

Replacing the Qt and FFmpeg libraries
-------------------------------------

Qt and the FFmpeg libraries are dynamically linked. You may replace these
shared libraries with your own compatible builds, for example to use a newer
or modified version, under the terms of their licences. Source code for the
exact versions used is available from the links above. To build the avcodec
library yourself, run scripts/build-ffmpeg.sh from the PictureViewer source.
