#!/bin/sh
# Build in a musl C++17 environment. The resulting guest package is offline.
set -eu
output=
licenses=
while [ "$#" -gt 0 ]; do
    case "$1" in
        --output) shift; [ "$#" -gt 0 ] || exit 2; output=$1 ;;
        --license-directory) shift; [ "$#" -gt 0 ] || exit 2; licenses=$1 ;;
        *) echo 'Use --output DIRECTORY --license-directory DIRECTORY.' >&2; exit 2 ;;
    esac
    shift
done
[ -n "$output" ] && [ -n "$licenses" ] || { echo 'Choose a fresh output directory and collected dependency notices.' >&2; exit 2; }
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repository=$(dirname -- "$source_dir")
for tool in g++ go python3 readelf sha256sum; do command -v "$tool" >/dev/null || { echo "Missing build dependency: $tool" >&2; exit 1; }; done
case "$(uname -m)" in
    x86_64|amd64) architecture=amd64; baseline='-march=x86-64 -mtune=generic' ;;
    aarch64|arm64) architecture=arm64; baseline='-march=armv8-a' ;;
    *) echo 'Build natively for Linux amd64 or arm64.' >&2; exit 1 ;;
esac
macros=$(printf '#include <features.h>\n' | g++ -dM -E -x c++ -)
if printf '%s\n' "$macros" | grep -Eq '__GLIBC__|__UCLIBC__|__BIONIC__'; then
    echo 'Use the musl build environment; guest packages must not inherit the builder glibc ABI.' >&2; exit 1
fi
python3 - "$output" "$licenses" <<'PY'
import os, pathlib, re, stat, sys
target=pathlib.Path(sys.argv[1]).absolute()
for parent in [target,*target.parents]:
    if parent.is_symlink(): raise SystemExit('Package output cannot traverse links')
if target.exists() and (not target.is_dir() or any(target.iterdir())): raise SystemExit('Use a fresh empty package output')
required=['musl.COPYRIGHT','OpenSSL.LICENSE','GCC.COPYING3','GCC.COPYING.RUNTIME','Boost.LICENSE','nlohmann-json.LICENSE','Go.LICENSE']
root=pathlib.Path(sys.argv[2])
if not root.is_dir() or any(p.is_symlink() for p in [root,*root.absolute().parents]): raise SystemExit('Notices cannot traverse links')
for path in root.iterdir():
    if path.is_symlink() or not stat.S_ISREG(path.stat().st_mode) or path.stat().st_nlink!=1 or not re.fullmatch(r'[A-Za-z0-9._@-]+',path.name):
        raise SystemExit('Only collected regular notice files are allowed')
    if path.stat().st_size>1024*1024: raise SystemExit('A dependency notice exceeds its size limit')
    fixed=set(required+['OpenSSL.NOTICE','DependencyVersions.json','NoticeSources.json'])
    # The collector includes the selected transitive module graph. Valid Go
    # module hosts are not limited to github.com and golang.org; retain the
    # collector's safe encoded path + exact v-prefixed version + notice name.
    module_notice=re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*_v[0-9][A-Za-z0-9._-]*\.(LICENSE|COPYING|NOTICE)[A-Za-z0-9._-]*',path.name,re.I)
    if path.name not in fixed and not module_notice: raise SystemExit('Unrecognized dependency notice filename: '+path.name)
for name in required:
    path=root/name
    if not path.is_file() or path.is_symlink() or not path.stat().st_size: raise SystemExit('A dependency notice is missing: '+name)
target.mkdir(parents=True,exist_ok=True)
(target/'bin').mkdir()
(target/'licenses').mkdir()
PY
output=$(CDPATH= cd -- "$output" && pwd)
cd "$source_dir"
# Relative source names and prefix maps keep developer build paths out of ELF
# diagnostics. No -march=native or architecture-specific host tuning is used.
g++ -std=c++17 -O2 -pthread -static -static-libgcc -static-libstdc++ $baseline -ffile-prefix-map="$repository"=. -s GuestTool.cpp -lcrypto -o "$output/bin/nanabox-guest-tool"
g++ -std=c++17 -O2 -pthread -static -static-libgcc -static-libstdc++ $baseline -ffile-prefix-map="$repository"=. -s GuestServiceSupervisor.cpp -o "$output/bin/nanabox-guest-supervisor"
g++ -std=c++17 -O2 -pthread -static -static-libgcc -static-libstdc++ $baseline -ffile-prefix-map="$repository"=. -s Plan9.cpp -o "$output/bin/nanabox-plan9"
(
    cd FilesystemServer
    CGO_ENABLED=0 GOOS=linux GOARCH="$architecture" GOAMD64=v1 go build -trimpath -ldflags='-s -w' -o "$output/bin/nanabox-guest-files" .
)
for binary in "$output"/bin/*; do
    if readelf -l "$binary" | grep -q 'INTERP'; then echo 'A package binary still requires an ELF interpreter.' >&2; exit 1; fi
    if readelf -d "$binary" 2>/dev/null | grep -q 'NEEDED'; then echo 'A package binary still requires a shared library.' >&2; exit 1; fi
done
cp "$source_dir/InstallLinuxGuestPackage.sh" "$output/InstallLinuxGuestPackage.sh"
cp "$source_dir/UninstallLinuxGuestPackage.sh" "$output/UninstallLinuxGuestPackage.sh"
cp "$source_dir/GuestGpuEnvironmentCompatibility.sh" "$output/GuestGpuEnvironmentCompatibility.sh"
cp "$source_dir/nanabox-guest-service.sh" "$output/nanabox-guest-service.sh"
cp "$repository/License.md" "$output/License.md"
cp "$repository/Documents/LinuxGuestCompatibility.md" "$output/LinuxGuestCompatibility.md"
cp "$repository/Documents/LinuxGuestLifecycle.md" "$output/LinuxGuestLifecycle.md"
cp "$repository/Documents/GpuGuestDeployment.md" "$output/GpuGuestDeployment.md"
cp "$repository/Documents/LinuxGuestInstallation.example.json" "$output/LinuxGuestInstallation.example.json"
cp "$licenses"/* "$output/licenses/"
printf '%s\n' "$architecture" > "$output/architecture.txt"
python3 - "$output" "$architecture" <<'PY'
import hashlib, json, pathlib, stat, sys
root=pathlib.Path(sys.argv[1]); entries=[]
for item in sorted(root.rglob('*')):
    if item.is_symlink(): raise SystemExit('Links cannot be packaged')
    if item.is_dir(): continue
    if not stat.S_ISREG(item.stat().st_mode): raise SystemExit('Only regular package files are allowed')
    name=item.relative_to(root).as_posix()
    if '\n' in name or '\r' in name or any(part in ('','..','.') for part in pathlib.PurePosixPath(name).parts): raise SystemExit('Invalid package name')
    entries.append({'Name':name,'Size':item.stat().st_size,'SHA256':hashlib.sha256(item.read_bytes()).hexdigest()})
(root/'package.json').write_text(json.dumps({'Version':1,'Architecture':sys.argv[2],'Linkage':'static-musl-and-cgo0','Files':entries},indent=2)+'\n',encoding='utf-8')
names=[e['Name'] for e in entries]+['package.json']
with (root/'SHA256SUMS').open('w',encoding='ascii',newline='\n') as output:
    for name in sorted(names): output.write(hashlib.sha256((root/name).read_bytes()).hexdigest()+'  '+name+'\n')
PY
printf 'Offline Linux guest package: %s\n' "$output"
