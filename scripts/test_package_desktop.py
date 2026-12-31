import argparse
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import subprocess
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile
from pathlib import Path

spec = importlib.util.spec_from_file_location('package_desktop', Path(__file__).with_name('package-desktop.py'))
package_desktop = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package_desktop)
stage_spec = importlib.util.spec_from_file_location('stage_installer', Path(__file__).with_name('stage-installer.py'))
stage_installer = importlib.util.module_from_spec(stage_spec)
stage_spec.loader.exec_module(stage_installer)


class DesktopPackageTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = (Path(self.temp.name) / 'repo').resolve()
        self.root.mkdir()
        previous = package_desktop.ROOT
        package_desktop.ROOT = self.root
        self.addCleanup(setattr, package_desktop, 'ROOT', previous)
        for name in ['LICENSE', 'README.md', 'README.en.md', 'START-HERE.txt', 'START-HERE.en.txt', 'assets/lumatape.svg', 'assets/lumatape.ico',
                     'third_party/README.md', 'third_party/README.en.md', 'desktop/src-tauri/README.md', 'desktop/src-tauri/README.en.md', 'desktop/src-tauri/Cargo.lock',
                     'cmd/lumatape-testcard/README.md', 'cmd/lumatape-testcard/README.en.md', 'internal/control/README.md', 'internal/control/README.en.md', 'internal/display/README.md', 'internal/display/README.en.md', 'internal/pointer/README.md', 'internal/pointer/README.en.md', 'native/capture/README.md', 'native/capture/README.en.md', 'scripts/windows-control-smoke/README.md', 'scripts/windows-control-smoke/README.en.md', 'scripts/windows-ui-smoke/README.md', 'scripts/windows-ui-smoke/README.en.md', 'desktop/src-tauri/icons/icon.png', 'desktop/src-tauri/updater.pub']:
            self.write(name, b'test notice\n')
        for name in ['README.md', 'README.en.md', 'shaders/README.md', 'shaders/README.en.md', 'WINDOWS_VALIDATION.md', 'WINDOWS_VALIDATION.en.md', 'PARALLELS_SMOKE.md', 'PARALLELS_SMOKE.en.md', 'CURRENT_STATE.md', 'ARCHITECTURE.md', 'ARCHITECTURE.en.md', 'PRIOR_ART_AUDIT.md', 'PRIOR_ART_AUDIT.en.md', 'SHADER_SPEC.md', 'SHADER_SPEC.en.md', 'UPDATES.md', 'UPDATES.en.md']:
            self.write('docs/' + name, b'Unqualified test fixture\n')
        self.write('docs/images/before-after.jpg', b'\xff\xd8\xffJPEG test fixture\n')
        self.write('docs/images/signal-strip.svg', b'<svg xmlns="http://www.w3.org/2000/svg"/>\n')
        for panel in ['game', 'screen']:
            for language in ['ru', 'en']:
                self.write(f'docs/images/{panel}-{language}.png', f'{panel}-{language}'.encode())
        for name in ['amber-crt.lumatape.glsl', 'cold-bleed.lumatape.glsl']:
            self.write('examples/shaders/' + name, b'Test shader fixture\n')
        pe = bytearray(256)
        pe[:2] = b'MZ'
        struct.pack_into('<I', pe, 0x3c, 128)
        pe[128:132] = b'PE\0\0'
        struct.pack_into('<H', pe, 132, 0x8664)
        struct.pack_into('<H', pe, 128 + 24 + 68, 2)
        self.shell = self.write('input/lumatape.exe', pe)
        for name in package_desktop.ENGINE:
            self.write('input/engine/' + name, pe)
        self.capture_pe(package_desktop.CAPTURE_EXPORTS)
        for name in ['GLFW-LICENSE.md', 'Go-LICENSE.txt', 'cppwinrt-LICENSE.txt', 'MSVC-STL-LICENSE.txt']:
            self.write('input/licenses/native/' + name, b'Native license\n')
        text = b'Rust dependency license\n'
        self.write('input/licenses/rust/sample-1.0/LICENSE', text)
        manifest = {'package_count': 1, 'missing_texts': [],
                    'cargo_lock_sha256': hashlib.sha256((self.root/'desktop/src-tauri/Cargo.lock').read_bytes()).hexdigest(),
                    'packages': [{'texts': [{'path': 'sample-1.0/LICENSE', 'sha256': hashlib.sha256(text).hexdigest()}]}]}
        self.write('input/licenses/rust/manifest.json', json.dumps(manifest).encode())
        self.args = argparse.Namespace(shell=self.shell, engine=self.root/'input/engine',
                                      licenses=self.root/'input/licenses', output=None,
                                      version='0.2.0', revision='test', build_time='unknown')

    def write(self, name, data):
        path = self.root/name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def run_package(self):
        with contextlib.redirect_stdout(io.StringIO()) as output:
            package_desktop.package(self.args)
        return json.loads(output.getvalue())

    def capture_pe(self, exports):
        return self.dll_pe('input/engine/lumatape_capture.dll', exports)

    def dll_pe(self, path, exports):
        names = sorted(exports)
        pe = bytearray(2048)
        pe[:2] = b'MZ'
        struct.pack_into('<I', pe, 0x3c, 128)
        pe[128:132] = b'PE\0\0'
        struct.pack_into('<HH', pe, 132, 0x8664, 1)
        struct.pack_into('<H', pe, 148, 240)
        struct.pack_into('<H', pe, 150, 0x2000)
        struct.pack_into('<H', pe, 152, 0x20b)
        struct.pack_into('<I', pe, 152+60, 512)
        struct.pack_into('<I', pe, 152+108, 16)
        struct.pack_into('<II', pe, 152+112, 0x1000, 384)
        struct.pack_into('<IIII', pe, 392+8, 1536, 0x1000, 1536, 512)
        struct.pack_into('<IIIII', pe, 512+20, len(names), len(names), 0x1040, 0x1080, 0x10c0)
        text = 768
        for i, name in enumerate(names):
            struct.pack_into('<I', pe, 576+i*4, 0x1500)
            struct.pack_into('<I', pe, 640+i*4, 0x1000+text-512)
            struct.pack_into('<H', pe, 704+i*2, i)
            encoded = name.encode('ascii') + b'\0'
            pe[text:text+len(encoded)] = encoded
            text += len(encoded)
        return self.write(path, pe)

    def test_optional_direct_card_is_verified_and_only_staged_on_request(self):
        for api in ('d3d11', 'd3d12', 'api'):
            with self.subTest(api=api):
                card = self.write('input/card.exe', self.shell.read_bytes())
                field = f'{api}_testcard'
                setattr(self.args, field, card)
                archive = Path(self.run_package()['archive'])
                name = f'{archive.stem}/tools/lumatape_{field}.exe'
                with zipfile.ZipFile(archive) as z:
                    self.assertEqual(z.read(name), card.read_bytes())
                    self.assertTrue(json.loads(z.read(f'{archive.stem}/BUILD-STATUS.json'))[field])
                card.write_bytes(b'broken')
                with self.assertRaisesRegex(ValueError, 'Invalid PE'):
                    self.run_package()
                setattr(self.args, field, None)
                with zipfile.ZipFile(self.run_package()['archive']) as z:
                    self.assertNotIn(name, z.namelist())

    def test_optional_addon_is_verified_and_does_not_bundle_a_runtime(self):
        source = Path(__file__).resolve().parents[1]
        notice = 'ReShade-SDK-LICENSE.md'
        for name in ['native/addon/README.md', 'native/addon/README.en.md', 'third_party/' + notice]:
            self.write(name, (source / name).read_bytes())
        for guide in ['README.md', 'README.en.md']:
            self.write('docs/'+guide, (source/'docs'/guide).read_bytes())
        self.write('input/ReShade64.dll', b'never ship')
        exports = ['AddonInit', 'AddonUninit', 'NAME', 'DESCRIPTION']
        self.args.addon = self.dll_pe('input/LumaTape.addon64', exports)
        path = Path(self.run_package()['archive'])
        good = path.read_bytes()
        prefix = path.stem + '/'
        with zipfile.ZipFile(path) as z:
            self.assertTrue(json.loads(z.read(prefix+'BUILD-STATUS.json'))['reshade_addon'])
            self.assertEqual(z.read(prefix+'add-ons/LumaTape.addon64'), self.args.addon.read_bytes())
            for guide in ['README.md', 'README.en.md']:
                self.assertEqual(z.read(prefix+'add-ons/'+guide), (source/'native/addon'/guide).read_bytes())
                self.assertIn(f'](../add-ons/{guide})'.encode(), z.read(prefix+'docs/'+guide))
            self.assertEqual(z.read(prefix+'licenses/native/'+notice), (source/'third_party'/notice).read_bytes())
            self.assertFalse(any(f.endswith('ReShade64.dll') for f in z.namelist()))
        self.write('third_party/'+notice, b'wrong')
        with self.assertRaisesRegex(ValueError, 'ReShade SDK license'):
            self.run_package()
        self.args.addon = self.dll_pe('input/bad.addon64', exports[1:])
        with self.assertRaisesRegex(ValueError, 'AddonInit'):
            self.run_package()
        self.assertEqual(path.read_bytes(), good)
        self.args.addon = None
        with zipfile.ZipFile(self.run_package()['archive']) as z:
            self.assertFalse(json.loads(z.read(prefix+'BUILD-STATUS.json'))['reshade_addon'])
            self.assertFalse(any('/add-ons/' in f or f.endswith(notice) for f in z.namelist()))

    def vulkan_inputs(self):
        # Exercise the actual manifest and pinned upstream license texts.
        source = Path(__file__).resolve().parents[1]
        for name in ['native/vulkan/VkLayer_lumatape.json',
                     'third_party/Vulkan-Headers-LICENSE.md', 'third_party/Vulkan-Headers-Apache-2.0.txt']:
            self.write(name, (source / name).read_bytes())
        self.write('input/vulkan-1.dll', b'loader must never ship')
        self.write('input/VkLayer_lumatape.json', b'stale build input')
        self.args.vulkan_layer = self.dll_pe('input/layer.dll', ['vkNegotiateLoaderLayerInterfaceVersion'])
        self.args.vulkan_testcard = self.write('input/scene.exe', self.shell.read_bytes())

    def test_vulkan_layer_and_card_are_optional_and_reproducible(self):
        self.vulkan_inputs()
        layer, card = self.args.vulkan_layer, self.args.vulkan_testcard
        for dll, exe in [(layer, card), (layer, None), (None, card), (None, None)]:
            with self.subTest(layer=bool(dll), card=bool(exe)):
                self.args.vulkan_layer = dll
                self.args.vulkan_testcard = exe
                result = self.run_package()
                self.assertEqual(self.run_package()['sha256'], result['sha256'])
                archive = Path(result['archive'])
                prefix = archive.stem + '/'
                files = {}
                if dll:
                    files['engine/vulkan/lumatape_vulkan.dll'] = dll
                    files['engine/vulkan/VkLayer_lumatape.json'] = self.root / 'native/vulkan/VkLayer_lumatape.json'
                if exe:
                    files['tools/lumatape_vulkan_testcard.exe'] = exe
                if dll or exe:
                    for name in ('Vulkan-Headers-LICENSE.md', 'Vulkan-Headers-Apache-2.0.txt'):
                        files['licenses/native/' + name] = self.root / 'third_party' / name
                with zipfile.ZipFile(archive) as z:
                    actual = {name[len(prefix):] for name in z.namelist() if 'vulkan' in name.lower()}
                    self.assertEqual(actual, set(files))
                    status = json.loads(z.read(prefix + 'BUILD-STATUS.json'))
                    self.assertEqual(status['vulkan_layer'], bool(dll))
                    self.assertEqual(status['vulkan_testcard'], bool(exe))
                    self.assertEqual('Vulkan' in status['backend'], bool(dll))
                    records = {r['name']: r['sha256'] for r in json.loads(z.read(prefix + 'SOURCE-FILES.json'))}
                    for name, path in files.items():
                        self.assertEqual(z.read(prefix + name), path.read_bytes())
                        self.assertEqual(records[name], hashlib.sha256(path.read_bytes()).hexdigest())

    def test_invalid_vulkan_inputs_keep_previous_archive(self):
        self.vulkan_inputs()
        archive = Path(self.run_package()['archive'])
        original = archive.read_bytes()
        manifest = self.root / 'native/vulkan/VkLayer_lumatape.json'
        invalid = json.loads(manifest.read_bytes())
        invalid['layer']['library_path'] = r'..\unexpected.dll'
        x86 = bytearray(self.args.vulkan_layer.read_bytes())
        struct.pack_into('<H', x86, 132, 0x014c)
        for path, broken, error in [
                (self.args.vulkan_layer, x86, 'Windows x64'),
                (self.args.vulkan_layer, self.shell.read_bytes(), 'Expected DLL'),
                (self.args.vulkan_layer, (self.args.engine/'lumatape_capture.dll').read_bytes(), 'vkNegotiate'),
                (self.args.vulkan_testcard, self.args.vulkan_layer.read_bytes(), 'Expected EXE'),
                (self.args.vulkan_testcard, b'broken', 'Invalid PE'),
                (manifest, json.dumps(invalid).encode(), 'Vulkan layer manifest'),
                (self.root/'third_party/Vulkan-Headers-LICENSE.md', b'broken', 'license checksum')]:
            with self.subTest(path=path, error=error):
                stored = path.read_bytes()
                path.write_bytes(broken)
                try:
                    with self.assertRaisesRegex(ValueError, error):
                        self.run_package()
                    self.assertEqual(archive.read_bytes(), original)
                finally:
                    path.write_bytes(stored)
        self.args.vulkan_layer = archive.with_suffix('') / 'engine/vulkan/lumatape_vulkan.dll'
        with self.assertRaisesRegex(ValueError, 'overlap'):
            self.run_package()

    def test_channel_metadata_matches_explicit_build_input_in_archive_and_manifest(self):
        for channel in ['unconfigured', 'configured']:
            with self.subTest(channel=channel):
                self.args.update_channel = channel
                result = self.run_package()
                archive = Path(result['archive'])
                prefix = archive.stem + '/'
                with zipfile.ZipFile(archive) as zipped:
                    raw = zipped.read(prefix + 'BUILD-STATUS.json')
                    status = json.loads(raw)
                    self.assertEqual(status['update_channel'], channel)
                    self.assertTrue(status['updater'].startswith(channel + ';'))
                    self.assertIn('required for settings', status['webview2'])
                    self.assertIn('separately for this portable ZIP', status['webview2'])
                    self.assertIn('on-demand local settings', status['interface'])
                    self.assertIn('no settings window at first launch', status['interface'])
                    if channel == 'configured':
                        self.assertIn('checks enabled', status['updater'])
                        self.assertIn('installation disabled for this portable ZIP', status['updater'])
                    else:
                        self.assertIn('no automatic network access', status['updater'])
                    records = json.loads(zipped.read(prefix + 'SOURCE-FILES.json'))
                    record = next(record for record in records if record['name'] == 'BUILD-STATUS.json')
                    self.assertEqual(record['sha256'], hashlib.sha256(raw).hexdigest())
                    self.assertIn(prefix + 'docs/UPDATES.md', zipped.namelist())

    def test_public_support_excludes_local_checkpoint_and_unlisted_documents(self):
        private = b'PRIVATE_LOCAL_CHECKPOINT_SENTINEL'
        self.write('docs/CURRENT_STATE.md', private)
        self.write('docs/local-session.md', private)
        self.write('docs/images/local-session.png', private)
        self.write('artifacts/session.log', private)
        support = self.root/'installer-support'
        package_desktop.copy_support_files(support, self.args.licenses)
        self.assertTrue((support/'LICENSE').is_file())
        for path in ['README.en.md', 'START-HERE.en.txt', 'docs/README.md', 'docs/README.en.md', 'docs/shaders/README.md', 'docs/shaders/README.en.md', 'internal/pointer/README.en.md', 'native/capture/README.md', 'third_party/README.en.md', 'desktop/src-tauri/README.en.md', 'desktop/src-tauri/icons/icon.png', 'desktop/src-tauri/updater.pub']:
            self.assertTrue((support/path).is_file(), path)
        self.assertTrue((support/'docs/UPDATES.md').is_file())
        translated_docs = ['ARCHITECTURE', 'PARALLELS_SMOKE', 'PRIOR_ART_AUDIT',
                           'SHADER_SPEC', 'UPDATES', 'WINDOWS_VALIDATION']
        for name in translated_docs:
            for language in ['', '.en']:
                path = Path('docs') / f'{name}{language}.md'
                self.assertEqual((support/path).read_bytes(), (self.root/path).read_bytes())
        self.assertTrue((support/'licenses/rust/manifest.json').is_file())
        readme_images = ['docs/images/before-after.jpg', 'docs/images/signal-strip.svg']
        readme_images.extend(f'docs/images/{panel}-{lang}.png'
                             for panel in ['game', 'screen'] for lang in ['ru', 'en'])
        for path in readme_images:
            self.assertEqual((support/path).read_bytes(), (self.root/path).read_bytes())
        self.assertFalse((support/'docs/images/local-session.png').exists())
        self.assertFalse((support/'docs/CURRENT_STATE.md').exists())
        self.assertFalse((support/'docs/local-session.md').exists())
        self.assertFalse((support/'BUILD-STATUS.json').exists())
        self.assertFalse((support/'engine').exists())
        result = self.run_package()
        with zipfile.ZipFile(result['archive']) as archive:
            names = archive.namelist()
            for path in readme_images:
                self.assertEqual(archive.read(f'{Path(result["archive"]).stem}/{path}'),
                                 (self.root/path).read_bytes())
            for name in translated_docs:
                path = f'docs/{name}.en.md'
                self.assertEqual(archive.read(f'{Path(result["archive"]).stem}/{path}'),
                                 (self.root/path).read_bytes())
            self.assertFalse(any('CURRENT_STATE' in name or 'local-session' in name for name in names))
            self.assertFalse(any(private in archive.read(name) for name in names))
        # Fresh public checkouts have no checkpoint, and still package identically.
        (self.root/'docs/CURRENT_STATE.md').unlink()
        self.assertEqual(self.run_package()['sha256'], result['sha256'])

    def test_default_channel_is_off_and_invalid_metadata_cannot_replace_package(self):
        result = self.run_package()
        archive = Path(result['archive'])
        original = archive.read_bytes()
        with zipfile.ZipFile(archive) as zipped:
            status = json.loads(zipped.read(archive.stem + '/BUILD-STATUS.json'))
            self.assertEqual(status['update_channel'], 'unconfigured')
        self.args.update_channel = 'partial'
        with self.assertRaisesRegex(ValueError, 'Update channel'):
            self.run_package()
        self.assertEqual(archive.read_bytes(), original)

    @unittest.skipUnless(os.name == 'posix', 'POSIX builder guard')
    def test_partial_channel_rejected_before_any_build_without_printing_values(self):
        script = Path(__file__).with_name('build-desktop.sh').resolve()
        for supplied in ['LUMATAPE_UPDATE_ENDPOINT', 'LUMATAPE_UPDATE_PUBLIC_KEY']:
            with self.subTest(supplied=supplied):
                env = dict(os.environ)
                env.pop('LUMATAPE_UPDATE_ENDPOINT', None)
                env.pop('LUMATAPE_UPDATE_PUBLIC_KEY', None)
                env[supplied] = 'PRIVATE_TEST_VALUE_MUST_NOT_BE_PRINTED'
                # An invalid input makes an accidental continuation fail, but the
                # expected error must come from the update guard before any build.
                result = subprocess.run(['sh', str(script), str(self.root/'absent-native')],
                                        env=env, text=True, capture_output=True, timeout=10)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('requires both', result.stderr)
                self.assertNotIn(env[supplied], result.stdout + result.stderr)
                self.assertEqual(result.stdout, '')

    def test_gpu_only_native_input_cannot_produce_or_replace_package(self):
        self.run_package()
        archive = self.root/'dist/lumatape-0.2.0-windows-x64.zip'
        previous = archive.read_bytes()
        self.capture_pe(package_desktop.CAPTURE_EXPORTS - {'vhs_capture_open_ex', 'vhs_capture_get_stats'})
        with self.assertRaisesRegex(ValueError, 'required package ABI.*vhs_capture_get_stats.*vhs_capture_open_ex'):
            self.run_package()
        self.assertEqual(previous, archive.read_bytes())
        self.assertFalse(list(archive.parent.glob('.desktop-*')))

    def test_partial_hdr_bridge_cannot_replace_package(self):
        archive = Path(self.run_package()['archive'])
        previous = archive.read_bytes()
        for symbol in ('vhs_capture_open_color', 'vhs_capture_begin_hdr', 'vhs_capture_present_hdr'):
            with self.subTest(symbol=symbol):
                self.capture_pe(package_desktop.CAPTURE_EXPORTS - {symbol})
                with self.assertRaisesRegex(ValueError, 'required package ABI.*' + symbol):
                    self.run_package()
                self.assertEqual(previous, archive.read_bytes())

    def test_native_input_without_gpu_interval_cannot_replace_package(self):
        archive = Path(self.run_package()['archive'])
        previous = archive.read_bytes()
        self.capture_pe(package_desktop.CAPTURE_EXPORTS - {'vhs_capture_interval_us'})
        with self.assertRaisesRegex(ValueError, 'required package ABI.*vhs_capture_interval_us'):
            self.run_package()
        self.assertEqual(previous, archive.read_bytes())

    def test_native_input_without_idle_health_check_cannot_replace_package(self):
        original = self.run_package()
        archive = Path(original['archive'])
        previous = archive.read_bytes()
        old_exports = package_desktop.CAPTURE_EXPORTS - {'vhs_capture_can_reuse_idle'}
        self.capture_pe(old_exports)
        with self.assertRaisesRegex(ValueError, 'required package ABI.*vhs_capture_can_reuse_idle'):
            self.run_package()
        self.assertEqual(previous, archive.read_bytes())
        self.assertFalse(list(archive.parent.glob('.desktop-*')))

    def test_installer_and_portable_ship_identical_game_modules(self):
        source = Path(__file__).resolve().parents[1]
        self.vulkan_inputs()
        self.args.vulkan_testcard = None
        self.args.addon = self.dll_pe('input/LumaTape.addon64',
                                      ['AddonInit', 'AddonUninit', 'NAME', 'DESCRIPTION'])
        for name in ['native/addon/README.md', 'native/addon/README.en.md',
                     'third_party/ReShade-SDK-LICENSE.md', 'docs/README.md', 'docs/README.en.md']:
            self.write(name, (source / name).read_bytes())
        self.write('desktop/src-tauri/resources/engine/lumatape_capture.dll',
                   (self.args.engine/'lumatape_capture.dll').read_bytes())
        support = self.root/'desktop/src-tauri/resources/support'
        with patch.object(stage_installer, 'ROOT', self.root), patch.object(stage_installer, 'PACKAGE', package_desktop):
            with contextlib.redirect_stdout(io.StringIO()):
                stage_installer.stage(self.args.licenses, self.args.addon, self.args.vulkan_layer)
            archive = Path(self.run_package()['archive'])
            with zipfile.ZipFile(archive) as z:
                files = {path.relative_to(support).as_posix(): path.read_bytes()
                         for path in support.rglob('*') if path.is_file()}
                excluded = {'lumatape.exe', 'BUILD-STATUS.json', 'SHA256SUMS.txt', 'SOURCE-FILES.json'}
                excluded.update('engine/' + name for name in package_desktop.ENGINE)
                expected = {name.split('/', 1)[1]: z.read(name) for name in z.namelist()
                            if name.split('/', 1)[1] not in excluded}
                self.assertIn('add-ons/LumaTape.addon64', files)
                self.assertIn('engine/vulkan/lumatape_vulkan.dll', files)
                self.assertEqual(files, expected)
            self.args.vulkan_layer.write_bytes(b'broken')
            with self.assertRaisesRegex(ValueError, 'Invalid PE'):
                stage_installer.stage(self.args.licenses, self.args.addon, self.args.vulkan_layer)
            self.assertEqual((support/'engine/vulkan/lumatape_vulkan.dll').read_bytes(),
                             files['engine/vulkan/lumatape_vulkan.dll'])

    def test_installer_stage_rejects_old_capture_before_replacing_support(self):
        support = self.root/'desktop/src-tauri/resources/support'
        sentinel = self.write('desktop/src-tauri/resources/support/previous.txt', b'keep on failure')
        engine = 'desktop/src-tauri/resources/engine/lumatape_capture.dll'
        with patch.object(stage_installer, 'ROOT', self.root), patch.object(stage_installer, 'PACKAGE', package_desktop):
            old = self.capture_pe(package_desktop.CAPTURE_EXPORTS - {'vhs_capture_can_reuse_idle'})
            self.write(engine, old.read_bytes())
            with self.assertRaisesRegex(ValueError, 'vhs_capture_can_reuse_idle'):
                stage_installer.stage(self.args.licenses)
            self.assertEqual(sentinel.read_bytes(), b'keep on failure')
            current = self.capture_pe(package_desktop.CAPTURE_EXPORTS)
            self.write(engine, current.read_bytes())
            with contextlib.redirect_stdout(io.StringIO()):
                stage_installer.stage(self.args.licenses)
            self.assertFalse(sentinel.exists())
            self.assertTrue((support/'docs/README.md').is_file())
            self.assertTrue((support/'licenses/rust/manifest.json').is_file())
            self.assertFalse(list(support.parent.glob('.support-*')))

    def test_malformed_export_table_is_rejected_before_staging(self):
        path = self.capture_pe(package_desktop.CAPTURE_EXPORTS)
        data = bytearray(path.read_bytes())
        struct.pack_into('<I', data, 512+32, 0x7fffffff)
        path.write_bytes(data)
        with self.assertRaisesRegex(ValueError, 'RVA'):
            self.run_package()
        self.assertFalse((self.root/'dist').exists())

    def test_exact_semver_archive_and_checksum_paths_are_preserved(self):
        result = self.run_package()
        folder = self.root/'dist/lumatape-0.2.0-windows-x64'
        archive = folder.with_name(folder.name + '.zip')
        checksum = folder.with_name(folder.name + '.zip.sha256')
        self.assertEqual(Path(result['archive']), archive)
        self.assertTrue(folder.is_dir())
        self.assertEqual(checksum.read_text(), f"{hashlib.sha256(archive.read_bytes()).hexdigest()}  lumatape-0.2.0-windows-x64.zip\n")
        self.assertFalse((folder.parent/'lumatape-0.2.zip').exists())
        self.assertFalse((folder.parent/'lumatape-0.2.zip.sha256').exists())
        with zipfile.ZipFile(archive) as zipped:
            self.assertIsNone(zipped.testzip())
            self.assertTrue(all(name.startswith(folder.name + '/') for name in zipped.namelist()))
            self.assertTrue(all(info.create_system == 3 for info in zipped.infolist()))
            self.assertNotIn(b'\r\n', zipped.read(folder.name + '/SOURCE-FILES.json'))
        first_bytes = archive.read_bytes()
        (folder/'stale.txt').write_text('must not carry over')
        self.run_package()
        self.assertEqual(archive.read_bytes(), first_bytes)
        self.assertFalse((folder/'stale.txt').exists())

    def test_rust_notices_cannot_be_missing_stale_or_tampered(self):
        lock = self.root/'desktop/src-tauri/Cargo.lock'
        original_lock = lock.read_bytes()
        lock.write_text('changed lock')
        with self.assertRaisesRegex(ValueError, 'does not match Cargo.lock'):
            self.run_package()
        lock.write_bytes(original_lock)
        text = self.root/'input/licenses/rust/sample-1.0/LICENSE'
        text.write_text('tampered')
        with self.assertRaisesRegex(ValueError, 'checksum'):
            self.run_package()
        self.assertEqual(list((self.root/'dist').iterdir()), [])
        (self.root/'input/licenses/rust/manifest.json').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing Rust'):
            self.run_package()

    def test_all_native_notices_are_required_before_replacing_a_package(self):
        result = self.run_package()
        archive = Path(result['archive'])
        original = archive.read_bytes()
        for name in package_desktop.NATIVE_NOTICES:
            with self.subTest(notice=name):
                path = self.args.licenses/'native'/name
                data = path.read_bytes()
                path.unlink()
                try:
                    with self.assertRaisesRegex(ValueError, 'Missing native notice:'):
                        self.run_package()
                    self.assertEqual(archive.read_bytes(), original)
                finally:
                    path.write_bytes(data)

    def test_sync_conflict_licenses_do_not_change_archive(self):
        initial = self.run_package()
        archive = Path(initial['archive'])
        first_bytes = archive.read_bytes()
        # Reproduce the observed iCloud LICENSE 2 duplicates after a build.
        for name in ['rust/sample-1.0/LICENSE 2', 'rust/sample-1.0/LICENSE 2.txt',
                     'rust/unrelated-9.9/LICENSE', 'rust/manifest 2.json',
                     'rust/THIRD-PARTY-NOTICES 2.txt', 'native/LICENSE',
                     'native/GLFW-LICENSE 2.md', 'README 2.txt',
                     'npm/packages/react/LICENSE 2', 'npm/manifest 2.json']:
            self.write('input/licenses/' + name, b'unreferenced sync conflict\n')
        self.write('input/licenses/rust/THIRD-PARTY-NOTICES.txt', b'stale index\n')
        repeated = self.run_package()
        self.assertEqual(initial['sha256'], repeated['sha256'])
        self.assertEqual(first_bytes, archive.read_bytes())
        with zipfile.ZipFile(archive) as zipped:
            prefix = 'lumatape-0.2.0-windows-x64/licenses/'
            actual = {name[len(prefix):] for name in zipped.namelist() if name.startswith(prefix)}
            expected = {'native/' + name for name in package_desktop.NATIVE_NOTICES}
            expected.update({'rust/manifest.json', 'rust/THIRD-PARTY-NOTICES.txt', 'rust/sample-1.0/LICENSE'})
            self.assertEqual(actual, expected)

    def test_tray_package_needs_no_npm_manifest_and_ignores_archived_notices(self):
        self.assertFalse((self.args.licenses/'npm').exists())
        self.assertFalse((self.root/'desktop/package-lock.json').exists())
        self.assertFalse((self.root/'third_party/frontend-provenance.json').exists())
        result = self.run_package()
        archive = Path(result['archive'])
        original = archive.read_bytes()
        # Even stale or corrupt archive inputs must not enter or gate the tray
        # distribution. The archived UI collector tests validate those separately.
        for name in ['manifest.json', 'packages/react/LICENSE', 'vendored/shadcn/LICENSE']:
            self.write('input/licenses/npm/' + name, b'STALE_NPM_SENTINEL')
        self.write('desktop/package-lock.json', b'STALE_NPM_SENTINEL')
        self.write('third_party/frontend-provenance.json', b'STALE_NPM_SENTINEL')
        self.assertEqual(self.run_package()['sha256'], result['sha256'])
        self.assertEqual(archive.read_bytes(), original)
        support = self.root/'installer-support'
        package_desktop.copy_support_files(support, self.args.licenses)
        self.assertFalse((support/'licenses/npm').exists())
        with zipfile.ZipFile(archive) as zipped:
            self.assertFalse(any('/licenses/npm/' in name for name in zipped.namelist()))
            self.assertFalse(any(b'STALE_NPM_SENTINEL' in zipped.read(name) for name in zipped.namelist()))


if __name__ == '__main__':
    unittest.main()
