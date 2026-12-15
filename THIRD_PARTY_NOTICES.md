# Third party notices

This file holds the licence notices that the licences of other software require us to show. It is not legal advice. Where a component's own licence file says something different, the component's own text governs.

The full list of packages, models, fonts and tools, each with its licence and a link, is in [CREDITS.md](CREDITS.md). The notices of the upstream projects that Texzel was built on are in [NOTICE](NOTICE).

## Opus codec (BSD-3-Clause)

The Opus codec is compiled into every firmware image (the sources come with Seeed's reSpeaker_Clip module, Opus 1.6.1). This notice must go with binary copies of the firmware.

```
Copyright 2001-2011 Xiph.Org, Skype Limited, Octasic,
                 Jean-Marc Valin, Timothy B. Terriberry,
                 CSIRO, Gregory Maxwell, Mark Borgerding,
                 Erik de Castro Lopo

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of Internet Society, IETF or IETF Trust, nor the
names of specific contributors, may be used to endorse or promote
products derived from this software without specific prior written
permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Nordic Semiconductor software (LicenseRef-Nordic-5-Clause)

The nRF Connect SDK, the SoftDevice Controller, MPSL and the nRF Fuel Gauge library are built into the images for Nordic boards. The licence says the software must only be used with a Nordic Semiconductor ASA integrated circuit, and that binary parts must not be reverse engineered, decompiled, modified or disassembled. A product that carries a Nordic chip, and its software updates, need not reproduce the notice. We reproduce it here for everyone else.

```
Copyright (c) 2018, Nordic Semiconductor ASA

All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form, except as embedded into a Nordic
   Semiconductor ASA integrated circuit in a product or a software update for
   such product, must reproduce the above copyright notice, this list of
   conditions and the following disclaimer in the documentation and/or other
   materials provided with the distribution.

3. Neither the name of Nordic Semiconductor ASA nor the names of its
   contributors may be used to endorse or promote products derived from this
   software without specific prior written permission.

4. This software, with or without modification, must only be used with a
   Nordic Semiconductor ASA integrated circuit.

5. Any software provided in binary form under this license must not be reverse
   engineered, decompiled, modified and/or disassembled.

THIS SOFTWARE IS PROVIDED BY NORDIC SEMICONDUCTOR ASA "AS IS" AND ANY EXPRESS
OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL NORDIC SEMICONDUCTOR ASA OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT
OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Apache-2.0 parts

Zephyr, MCUboot, hal_espressif and ESP-IDF components, Mbed TLS and the Seeed reSpeaker_Clip module are under the Apache License 2.0 (`LICENSES/Apache-2.0.txt`). Files that Texzel changes carry a notice that they were changed. The patches in `patches/` change Apache-2.0 files, and the patches stay Apache-2.0. The Espressif Bluetooth and radio libraries (`libbtdm_app.a`, `libphy.a`, `libcoexist.a` and others) are binary only, under Espressif's Apache-2.0 terms in `zephyr/blobs/license.txt` of hal_espressif.

## MIT

* The Unity test framework (`tests/unity/LICENSE.txt` stays). It is not part of an image.
* Omi, and the earlier fork of Omi. The firmware began as a rebase of both. The full MIT notice for them is here (see also `NOTICE` items 1 and 5):

```
Copyright (c) 2024 Based Hardware Contributors
Copyright (c) 2026 memrii contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Other licences

The full list, with links, is in [CREDITS.md](CREDITS.md). The licence audit of the build is in `docs/licences.md`.

## Device pictures (MIT)

The pictures of the Omi CV1 and the Omi DevKit 2 in `docs/devices/` come from [BasedHardware/omi](https://github.com/BasedHardware/omi). The picture of the XIAO ESP32S3 Sense comes from [Seeed-Studio/OSHW-XIAO-Series](https://github.com/Seeed-Studio/OSHW-XIAO-Series). We changed the size and the background. The picture of the reSpeaker Clip is our own render. Seeed did not make or approve it.

```
MIT License

Copyright (c) 2024 Based Hardware Contributors
Copyright (c) 2024 Seeed-Projects

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
