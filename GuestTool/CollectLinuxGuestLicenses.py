#!/usr/bin/env python3
"""Collect redistribution notices in the build environment, never in a guest."""
import argparse
import json
import pathlib
import re
import shutil
import subprocess
import urllib.request
import urllib.error


def output(*arguments, **keywords):
    return subprocess.check_output(arguments, text=True, **keywords).strip()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', required=True)
    parser.add_argument('--musl-version', required=True)
    args = parser.parse_args()
    target = pathlib.Path(args.output).absolute()
    if target.exists() and (not target.is_dir() or any(target.iterdir())):
        raise SystemExit('Choose a fresh empty notice directory')
    if any(path.is_symlink() for path in [target, *target.parents]):
        raise SystemExit('Notice output cannot traverse links')
    target.mkdir(parents=True, exist_ok=True)
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+', args.musl_version):
        raise SystemExit('Specify the actual musl source version')
    macros = output('g++', '-dM', '-E', '-x', 'c++', '-', input='#include <nlohmann/json.hpp>\n')
    json_version = '.'.join(re.search(r'^#define NLOHMANN_JSON_VERSION_' + key + r'\s+([0-9]+)$', macros, re.M).group(1)
                            for key in ('MAJOR', 'MINOR', 'PATCH'))
    gcc_major = output('g++', '-dumpversion').split('.')[0]
    if not gcc_major.isdecimal():
        raise SystemExit('Cannot determine the GCC source branch')
    openssl_version = output('pkg-config', '--modversion', 'libcrypto')
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+', openssl_version):
        raise SystemExit('Cannot determine the OpenSSL source release')
    sources = {
        'musl.COPYRIGHT': 'https://git.musl-libc.org/cgit/musl/plain/COPYRIGHT?h=v' + args.musl_version,
        'OpenSSL.LICENSE': 'https://raw.githubusercontent.com/openssl/openssl/openssl-' + openssl_version + '/LICENSE.txt',
        'GCC.COPYING3': 'https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-' + gcc_major + '/COPYING3',
        'GCC.COPYING.RUNTIME': 'https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-' + gcc_major + '/COPYING.RUNTIME',
        'Boost.LICENSE': 'https://www.boost.org/LICENSE_1_0.txt',
        'nlohmann-json.LICENSE': 'https://raw.githubusercontent.com/nlohmann/json/v' + json_version + '/LICENSE.MIT',
    }
    for name, url in sources.items():
        with urllib.request.urlopen(url, timeout=30) as response:
            content = response.read(1024 * 1024 + 1)
        if not content or len(content) > 1024 * 1024 or b'<html' in content.lower():
            raise SystemExit('Invalid dependency notice: ' + name)
        (target / name).write_bytes(content)
    notice_url = 'https://raw.githubusercontent.com/openssl/openssl/openssl-' + openssl_version + '/NOTICE'
    try:
        with urllib.request.urlopen(notice_url, timeout=30) as response:
            notice = response.read(1024 * 1024 + 1)
        if not notice or len(notice) > 1024 * 1024 or b'<html' in notice.lower():
            raise SystemExit('Invalid OpenSSL attribution notice')
        (target / 'OpenSSL.NOTICE').write_bytes(notice)
        sources['OpenSSL.NOTICE'] = notice_url
    except urllib.error.HTTPError as error:
        if error.code != 404:
            raise
    goroot = pathlib.Path(output('go', 'env', 'GOROOT'))
    shutil.copyfile(goroot / 'LICENSE', target / 'Go.LICENSE')
    module_root = pathlib.Path(__file__).resolve().parent / 'FilesystemServer'
    output('go', 'mod', 'download', cwd=module_root)
    documents = output('go', 'list', '-m', '-json', 'all', cwd=module_root)
    decoder = json.JSONDecoder()
    count = 0
    while documents.strip():
        module, end = decoder.raw_decode(documents.lstrip())
        documents = documents.lstrip()[end:]
        if module.get('Main'):
            continue
        if module.get('Replace') or not module.get('Path') or not module.get('Version') or module.get('Error'):
            raise SystemExit('Module notices require an unreplaced versioned module: ' + str(module.get('Path')))
        # Lazy module loading can include a selected transitive module in the
        # build list without extracting its source. Fetch that exact version;
        # do not mistake an absent cache directory for a replaced dependency.
        directory_name = module.get('Dir')
        if not directory_name:
            downloaded = json.loads(output('go', 'mod', 'download', '-json',
                                           module['Path'] + '@' + module['Version'], cwd=module_root))
            if (downloaded.get('Error') or downloaded.get('Path') != module['Path']
                    or downloaded.get('Version') != module['Version'] or not downloaded.get('Dir')):
                raise SystemExit('Cannot collect the exact module source: ' + module['Path'])
            directory_name = downloaded['Dir']
        directory = pathlib.Path(directory_name)
        notices = sorted(path for path in directory.iterdir()
                         if path.name.upper().startswith(('LICENSE', 'COPYING', 'NOTICE')) and path.is_file())
        if not notices:
            raise SystemExit('A linked Go module has no collected notice: ' + module['Path'])
        prefix = re.sub(r'[^A-Za-z0-9._-]', '_', module['Path'] + '@' + module['Version'])
        for notice in notices:
            if notice.is_symlink() or notice.stat().st_size > 1024 * 1024:
                raise SystemExit('Invalid module notice')
            shutil.copyfile(notice, target / (prefix + '.' + notice.name))
            count += 1
    summary = {'musl': args.musl_version, 'OpenSSL': openssl_version, 'GCCMajor': gcc_major,
               'nlohmann-json': json_version, 'Go': output('go', 'version'), 'ModuleNoticeFiles': count}
    (target / 'DependencyVersions.json').write_text(json.dumps(summary, indent=2) + '\n', encoding='utf-8')
    (target / 'NoticeSources.json').write_text(json.dumps(sources, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
