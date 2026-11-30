# Guest filesystem host package notices

NanaBox is distributed under its accompanying [License.md](License.md).
This host package does not contain WinFsp runtime DLLs, its kernel driver, or a
WinFsp installer. Install a supported native WinFsp runtime separately. Building
against the WinFsp SDK and loading the installed runtime does not distribute that
runtime in this package.

WinFsp - Windows File System Proxy, Copyright (C) Bill Zissimopoulos.
[WinFsp repository](https://github.com/winfsp/winfsp).
WinFsp is licensed under GPLv3 with additional permissions for FLOSS linking and
distribution of unmodified official installers. Refer to the
[WinFsp license and exception](https://github.com/winfsp/winfsp/blob/master/License.txt).
The host package links to the separately installed native WinFsp DLL through the
published WinFsp SDK and Launch API.

## JSON for Modern C++

The inventory client and namespace provider use nlohmann/json through Mile.Json.
[Source and license](https://github.com/nlohmann/json/tree/v3.12.0).

MIT License

Copyright (c) 2013-2025 Niels Lohmann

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

## Existing NanaBox dependencies

The NanaBox license lists C++/WinRT and the Mile libraries used by the application.
The package builder also copies available root license files for the exact
restored Mile package versions into separately named notice files. Those files
contain dependency notices only; package manifests contain relative names and
content hashes, without local package-cache locations.

The guest filesystem server is a separate guest-side package with its own
vendored license inventory under `GuestTool/FilesystemServer/licenses`. That
server and its Go dependencies are not included in this host-only package.
