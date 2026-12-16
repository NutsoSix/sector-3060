# Third-party software

SECTOR 3060 includes the following components.

## SECTOR-9 engine

The S-9 ENGINE (sampler, disk readers, CHOP, STRETCH, DAC / PREAMP machines)
comes from SECTOR-9 (NutsoSix, AGPLv3: https://github.com/NutsoSix/sector9),
commit 81f2776. The disk formats were worked out from public documentation
and from measuring real disks. These projects were used as documentation:
akaiutil and EnsoniqFS (GPL-2.0), emu3fs and emu3bm (GPL), mpc2emu (GPL),
epstool, samplerdisc (MIT) and the S-760 Emulator (BSD). There is one
exception. The E-mu Emulator III envelope time table (128 values) is taken
from emu3bm (David García Goñi, GPLv3), whose license combines with the
AGPLv3 (AGPLv3 section 13). No other code from these projects is included.

## NeuralAmpModelerCore

https://github.com/sdatkinson/NeuralAmpModelerCore

MIT License

Copyright (c) 2023 Steven Atkinson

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

## Eigen

https://eigen.tuxfamily.org/ - Mozilla Public License 2.0 (bundled with
NeuralAmpModelerCore). Source: https://gitlab.com/libeigen/eigen

## nlohmann/json

https://github.com/nlohmann/json - MIT License, Copyright (c) 2013-2022 Niels
Lohmann (bundled with NeuralAmpModelerCore).

## JUCE 9.0.1

https://github.com/juce-framework/JUCE

Used under the GNU Affero General Public License v3 (JUCE's open-source
option). SECTOR 3060 as a whole is therefore licensed under the AGPLv3
(see LICENSE.txt).

## VST3 SDK (bundled with JUCE)

https://github.com/steinbergmedia/vst3sdk - MIT License, Copyright (c) 2025
Steinberg Media Technologies GmbH.

## ASIO interface headers (bundled with JUCE, standalone app only)

Steinberg ASIO SDK headers, used under the GNU General Public License v3,
which combines with the AGPLv3. ASIO is a trademark of Steinberg Media
Technologies GmbH.

## Microsoft WebView2 SDK (static loader)

https://www.nuget.org/packages/Microsoft.Web.WebView2 - Copyright (C)
Microsoft Corporation, BSD-style license (see the package's LICENSE.txt). The
UI runs in the Microsoft Edge WebView2 Runtime that comes with Windows.

## Fonts (SIL Open Font License 1.1)

- Chakra Petch - Copyright 2018 The Chakra Petch Project Authors
  (https://github.com/m4rc1e/Chakra-Petch). See OFL-chakrapetch.txt.
- VT323 - Copyright 2011 The VT323 Project Authors (peter.hull@oikoi.com).
  See OFL-vt323.txt.
