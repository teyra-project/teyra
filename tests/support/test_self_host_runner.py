#!/usr/bin/env python3
"""Check the self-host harness without starting a compiler."""
import importlib.util
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock


runner_path = Path(__file__).resolve().parents[1] / 'full_self_host.py'
spec = importlib.util.spec_from_file_location('full_self_host', runner_path)
self_host = importlib.util.module_from_spec(spec)
spec.loader.exec_module(self_host)


def accepted_as_rejection(check, build=None):
    with tempfile.TemporaryDirectory(prefix='teyra-negative-') as tmp:
        base = Path(tmp)
        project = base / 'project'
        (project / 'tests').mkdir(parents=True)
        case = {'name': 'invalid', 'expect': 'reject', 'files': {'main.te': 'invalid'},
                'reject_build': build is not None}
        manifest = {'version': 1, 'cases': [case]}
        (project / 'tests' / 'self_host_corpus.json').write_text(json.dumps(manifest), encoding='utf-8')
        runner = self_host.Runner(project, base / 'work', 10)

        def command(label, args, **kwargs):
            status, message = build if label.endswith('-build-reject') else check
            stdout, stderr = base / 'stdout', base / 'stderr'
            stdout.write_text('', encoding='utf-8')
            stderr.write_text(message, encoding='utf-8')
            return status, stdout, stderr

        runner.command = command
        try:
            runner.corpus('probe', Path('core'), Path('jsx'))
            return True
        except self_host.Failure:
            return False


class NegativeCorpusTests(unittest.TestCase):
    def test_compiler_error_is_accepted(self):
        error = (1, 'error: invalid source\n')
        self.assertTrue(accepted_as_rejection(error))
        self.assertTrue(accepted_as_rejection(error, error))

    def test_crashes_and_unexpected_exits_fail(self):
        bad_outcomes = ((0, ''), (-11, 'error: interrupted\n'), (101, 'error: panic\n'),
                        (1, 'AddressSanitizer: crash\n'), (1, ''))
        for outcome in bad_outcomes:
            with self.subTest(outcome=outcome):
                self.assertFalse(accepted_as_rejection(outcome))
                self.assertFalse(accepted_as_rejection((1, 'error: invalid source\n'), outcome))


class ReachabilityIrTests(unittest.TestCase):
    def run_case(self, emitted):
        with tempfile.TemporaryDirectory(prefix='teyra-ir-absence-') as tmp:
            base = Path(tmp)
            project = base / 'project'
            (project / 'tests').mkdir(parents=True)
            case = {'name': 'tree_shaking', 'expect': 'run', 'files': {'main.te': 'valid'},
                    'stdout': 'ok\n', 'ir_absent': ['unreachable_symbol']}
            (project / 'tests' / 'self_host_corpus.json').write_text(
                json.dumps({'version': 1, 'cases': [case]}), encoding='utf-8')
            runner = self_host.Runner(project, base / 'work', 10)

            def command(label, args, **kwargs):
                stdout, stderr = base / (label + '.out'), base / (label + '.err')
                stdout.write_text(emitted if label.endswith('-emit-ir') else 'ok\n', encoding='utf-8')
                stderr.write_text('', encoding='utf-8')
                return 0, stdout, stderr

            runner.command = command
            runner.corpus('probe', Path('core'), Path('jsx'))

    def test_unreachable_ir_symbol_is_rejected(self):
        self.run_case('reachable_symbol')
        with self.assertRaises(self_host.Failure):
            self.run_case('reachable_symbol unreachable_symbol')


class TimeoutCopyTests(unittest.TestCase):
    def test_bootstrap_and_stage_copies_preserve_program_limits(self):
        with tempfile.TemporaryDirectory(prefix='teyra-timeouts-') as tmp:
            runner = self_host.Runner(self_host.ROOT, Path(tmp), 7200, low_load=True)
            bootstrap = runner.bootstrap_shadow()
            stage = runner.shadow()
            for folder, executable, seconds in (
                (bootstrap, 'env!("CARGO_BIN_EXE_teyra")', 1800),
                (stage, 'teyra_test_executable()', 7200),
            ):
                tests = folder / 'tests'
                helper = (tests / 'async_closures.rs').read_text(encoding='utf-8')
                self.assertIn(f'program == std::ffi::OsStr::new({executable})', helper)
                self.assertIn('std::env::var_os("TEYRA_CLANG")', helper)
                self.assertIn(f'{{ {seconds} }} else {{ 60 }}', helper)
                target = (tests / 'target_cfg.rs').read_text(encoding='utf-8')
                self.assertIn(f'started.elapsed() < Duration::from_secs({seconds})', target)
                results = (tests / 'results.rs').read_text(encoding='utf-8')
                self.assertIn(f'.spawn(&clang, &clang_args)\n        .wait(Duration::from_secs({seconds}))', results)
                self.assertIn('.spawn(binary.as_os_str(), &[] as &[&str])\n        .wait(Duration::from_secs(60))', results)
                self.assertIn(f'process.wait(Duration::from_secs({seconds}))', results)
                boxes = (tests / 'boxes.rs').read_text(encoding='utf-8')
                self.assertIn('start.elapsed() > Duration::from_secs(60)', boxes)

    def test_unknown_special_deadline_is_an_error(self):
        with self.assertRaises(self_host.Failure):
            self_host.extend_compiler_timeouts('', Path('target_cfg.rs'), 'compiler()', 600)

    def test_configured_bootstrap_deadline_is_used(self):
        with tempfile.TemporaryDirectory(prefix='teyra-timeouts-custom-') as tmp:
            runner = self_host.Runner(self_host.ROOT, Path(tmp), 7200, low_load=True,
                                      compiler_timeout=1234)
            folder = runner.bootstrap_shadow()
            helper = (folder / 'tests' / 'async_closures.rs').read_text(encoding='utf-8')
            self.assertIn('{ 1234 } else { 60 }', helper)


class CommandTimeoutTests(unittest.TestCase):
    def test_low_load_default_and_explicit_override(self):
        with tempfile.TemporaryDirectory(prefix='teyra-timeout-cli-') as tmp:
            for options, expected in (([], 7200), (['--low-load'], 86400),
                                      (['--low-load', '--timeout', '90'], 90)):
                observed = []
                argv = ['full_self_host.py', '--work', tmp, *options]
                with self.subTest(options=options), \
                     mock.patch.object(self_host.sys, 'argv', argv), \
                     mock.patch.object(self_host.sys, 'stdout', io.StringIO()), \
                     mock.patch.object(self_host.os, 'nice', return_value=0, create=True), \
                     mock.patch.dict(self_host.os.environ, {}, clear=False), \
                     mock.patch.object(self_host.Runner, 'run_all', lambda runner: observed.append(runner.timeout)):
                    self.assertEqual(self_host.main(), 0)
                self.assertEqual(observed, [expected])


class ProxyRoutingTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='teyra-proxy-')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        proxy_path = Path(__file__).with_name('teyra_stage_proxy.py')
        proxy_spec = importlib.util.spec_from_file_location('teyra_stage_proxy', proxy_path)
        self.proxy = importlib.util.module_from_spec(proxy_spec)
        proxy_spec.loader.exec_module(self.proxy)
        self.core = self.root / 'core'
        self.jsx = self.root / 'jsx'
        self.env = os.environ.copy()
        self.env.update({'TEYRA_SELF_HOST_CORE': str(self.core), 'TEYRA_SELF_HOST_JSX': str(self.jsx)})
        self.env.pop('TEYRA_JSX_MACRO', None)

    def select(self, files, arguments=None):
        for name, source in files.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(source, encoding='utf-8')
        main = self.root / 'main.te'
        args = ['check', str(main)] if arguments is None else arguments
        selected = []

        def execute(executable, argv):
            selected.append({'compiler': Path(executable).name,
                             'macro': os.environ.get('TEYRA_JSX_MACRO'), 'args': argv[1:]})

        with mock.patch.object(self.proxy.sys, 'argv', ['teyra_stage_proxy.py', *args]), \
             mock.patch.dict(os.environ, self.env, clear=True), \
             mock.patch.object(self.proxy.os, 'execv', side_effect=execute):
            self.proxy.main()
        self.assertEqual(len(selected), 1)
        return selected[0]

    def test_reexport_imports_extension_through_relative_modules(self):
        result = self.select({'main.te': 'import {render} from "./bridge";fn main(){render!(<Tag/>);}',
                              'bridge.te': 'export {jsx as render} from "teyra/jsx";'})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertIsNone(result['macro'])

    def test_regular_macro_named_jsx_keeps_plain_compiler(self):
        result = self.select({'main.te': 'macro jsx(value:expr)=>value;fn main(){jsx!(42);}'})
        self.assertEqual(result['compiler'], 'core')
        self.assertIsNone(result['macro'])

    def test_direct_local_markup_opts_in_to_its_module(self):
        result = self.select({'main.te': 'macro jsx(value:expr)=>value;fn main(){jsx!{<Tag/>};}'})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertEqual(result['macro'], str(self.root / 'main.te'))

    def test_forwarded_local_markup_is_detected(self):
        result = self.select({'main.te': 'macro jsx(x:expr)=>x;macro tokens wrap{(x $x:expr)=>jsx!(<Tag/>);}'})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertEqual(result['macro'], str(self.root / 'main.te'))

    def test_markup_capture_forwarded_to_local_jsx_is_detected(self):
        result = self.select({'main.te': 'macro jsx(x:expr)=>x;macro tokens wrap{($x:expr)=>jsx!($x);}'
                                         'fn main(){wrap!(<Tag/>);}'})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertEqual(result['macro'], str(self.root / 'main.te'))

    def test_imported_local_macro_alias_and_reexport_are_resolved(self):
        result = self.select({'main.te': 'import {render} from "./bridge";fn main(){render!(<Tag/>);}',
                              'bridge.te': 'export {jsx as render} from "./lib";',
                              'lib.te': 'export macro jsx(x:expr)=>x;'})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertEqual(result['macro'], str(self.root / 'lib.te'))

    def test_local_macro_namespace_import_is_resolved(self):
        result = self.select({'main.te': 'import * as lib from "./lib";fn main(){lib.jsx!(<Tag/>);}',
                              'lib.te': 'export macro jsx(x:expr)=>x;'})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertEqual(result['macro'], str(self.root / 'lib.te'))

    def test_cyclic_reexports_terminate(self):
        result = self.select({'main.te': 'import {render} from "./a";fn main(){render!(<Tag/>);}',
                              'a.te': 'export {render} from "./b";',
                              'b.te': 'export {render} from "./a";'})
        self.assertEqual(result['compiler'], 'core')

    def test_long_reexport_chain_does_not_recurse(self):
        root = self.root
        files = {root / 'main.te': 'import {render} from "./m0";fn main(){render!(<Tag/>);}',
                 root / 'last.te': 'export macro jsx(x:expr)=>x;'}
        for index in range(1021):
            target = f'./m{index + 1}' if index < 1020 else './last'
            names = 'render' if index < 1020 else 'jsx as render'
            files[root / f'm{index}.te'] = f'export {{{names}}} from "{target}";'
        with mock.patch.object(Path, 'read_text', autospec=True,
                               side_effect=lambda path, **kwargs: files[path]):
            enabled, module = self.proxy.choose_extension(root / 'main.te')
        self.assertTrue(enabled)
        self.assertEqual(module, root / 'last.te')

    def test_package_markup_does_not_hijack_a_regular_local_macro(self):
        result = self.select({'main.te': 'import {render} from "./bridge";macro jsx(x:expr)=>x;'
                                         'fn main(){jsx!(42);render!(<Tag/>);}',
                              'bridge.te': 'export {jsx as render} from "teyra/jsx";'})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertIsNone(result['macro'])

    def test_comments_and_strings_do_not_select_an_extension(self):
        result = self.select({'main.te': '/* import {jsx} from "teyra/jsx"; /* nested */ */\n'
                                         '// macro jsx(x:expr)=>x;jsx!(<Tag/>);\n'
                                         'fn main(){let message="import {jsx} from \\"teyra/jsx\\"";}'})
        self.assertEqual(result['compiler'], 'core')
        self.assertIsNone(result['macro'])

    def test_escaped_import_and_project_root_paths_are_followed(self):
        result = self.select({'main.te': 'import {render} from "@/bridge";fn main(){render!(<Tag/>);}',
                              'bridge.te': "export {jsx as render} from 'teyra/\\u006a\\u0073x';"})
        self.assertEqual(result['compiler'], 'jsx')
        self.assertIsNone(result['macro'])

    def test_missing_and_invalid_import_paths_are_left_to_the_compiler(self):
        for source in ('import {x} from "./missing";fn main(){}',
                       'import {x} from "./\\0invalid";fn main(){}'):
            with self.subTest(source=source):
                result = self.select({'main.te': source})
                self.assertEqual(result['compiler'], 'core')

    def test_arguments_after_separator_do_not_select_a_source(self):
        source = str(self.root / 'main.te')
        result = self.select({'main.te': 'import {jsx} from "teyra/jsx";'},
                             arguments=['run', '--', source])
        self.assertEqual(result['compiler'], 'core')
        self.assertEqual(result['args'], ['run', '--', source])

    def test_existing_jsx_and_ordinary_macro_corpus_routing(self):
        cases = json.loads(self_host.CORPUS.read_text(encoding='utf-8'))['cases']
        names = {'jsx_explicit_package', 'jsx_local_macro_opt_in', 'jsx_forwarded_tokens',
                 'bad_jsx', 'bad_jsx_props', 'jsx_import_alias', 'jsx_import_reexport',
                 'ordinary_macro_named_jsx'}
        selected = [case for case in cases if case['name'] in names]
        self.assertEqual({case['name'] for case in selected}, names)
        for case in selected:
            with self.subTest(case=case['name']):
                result = self.select(case['files'])
                self.assertEqual(result['compiler'], 'jsx' if case.get('jsx') else 'core')
                self.assertEqual(result['macro'], str(self.root / 'main.te') if case.get('local_jsx') else None)


if __name__ == '__main__':
    unittest.main()
