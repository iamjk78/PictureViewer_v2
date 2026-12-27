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

FFmpeg libraries (used by the Qt Multimedia backend and shipped by Qt)
  Licence: GNU Lesser General Public License version 2.1 or later
  (LGPL-2.1-or-later).
  Licence text: LGPL-2.1.txt
  Source code: https://ffmpeg.org/download.html and https://download.qt.io/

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
exact versions used is available from the links above.
