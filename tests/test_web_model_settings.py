"""本机模型配置的持久化、密钥保护、热更新和 HTTP 边界测试。"""

import json
import os
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from unittest.mock import patch

from web_api import DdsWebRequestHandler
from web_model_settings import WebModelSettings, _protect


class ModelSettingsTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / '.local' / 'model-settings.json'
        self.defaults = ('environment-key', 'https://example.test/v1', 'original-model', 120)
        self.patch = patch('web_model_settings.model_settings', return_value=self.defaults)
        self.patch.start()
        self.addCleanup(self.patch.stop)
        self.store = WebModelSettings(self.path)

    def payload(self, **overrides):
        return {'base_url': self.defaults[1], 'model': 'updated-model', 'api_key': '', **overrides}

    def test_defaults_blank_key_round_trip_and_reset(self):
        self.assertFalse(self.path.exists())
        self.assertEqual(self.store.public()['api_key_source'], 'environment')
        result = self.store.save(self.payload())
        self.assertNotIn(self.defaults[0], json.dumps(result))
        self.assertNotIn(self.defaults[0], self.path.read_text())
        restored = WebModelSettings(self.path)
        self.assertEqual(restored.current(), (self.defaults[0], self.defaults[1], 'updated-model', 120))
        restored.reset()
        self.assertFalse(self.path.exists())
        self.assertEqual(restored.current(), self.defaults)

    @unittest.skipUnless(os.name == 'nt', 'Windows DPAPI')
    def test_key_is_encrypted_and_survives_reload_without_echo(self):
        secret = 'test-only-private-key-123'
        result = self.store.save(self.payload(api_key=secret))
        self.assertNotIn(secret, self.path.read_text())
        self.assertNotIn(secret, json.dumps(result))
        self.assertEqual(result['api_key_source'], 'local')
        restored = WebModelSettings(self.path)
        self.assertEqual(restored.current()[0], secret)
        restored.save(self.payload(model='another-model'))
        self.assertEqual(WebModelSettings(self.path).current()[0], secret)
        self.assertEqual(_protect(_protect(b'test-round-trip'), decrypt=True), b'test-round-trip')

    def test_invalid_inputs_and_endpoint_changes_do_not_mutate_active_settings(self):
        for payload in [self.payload(model=''), self.payload(model='x\ny'),
                        self.payload(base_url='file:///secret'), self.payload(base_url='https://a.test/v1?key=x'),
                        self.payload(base_url='https://u:p@a.test/v1'), self.payload(base_url='https://a.test:bad/v1'),
                        self.payload(base_url='https://a.test/chat/completions'), self.payload(api_key=32),
                        self.payload(api_key='key\nheader'), self.payload(base_url='https://other.test/v1')]:
            with self.subTest(payload=payload), self.assertRaises(ValueError):
                self.store.save(payload)
        self.assertEqual(self.store.current(), self.defaults)
        self.assertFalse(self.path.exists())

    def test_failed_write_keeps_last_successful_configuration(self):
        self.store.save(self.payload())
        previous = self.path.read_bytes()
        with patch('web_model_settings.os.replace', side_effect=OSError('denied')):
            with self.assertRaisesRegex(ValueError, '无法保存'):
                self.store.save(self.payload(model='not-saved'))
        self.assertEqual(self.store.current()[2], 'updated-model')
        self.assertEqual(self.path.read_bytes(), previous)
        self.assertEqual(len(list(self.path.parent.iterdir())), 1)

    def test_damaged_config_can_be_repaired_in_ui(self):
        self.path.parent.mkdir()
        self.path.write_text('{broken', encoding='utf-8')
        restored = WebModelSettings(self.path)
        self.assertIsNotNone(restored.public()['error'])
        self.assertEqual(restored.current(), self.defaults)
        restored.save(self.payload())
        self.assertIsNone(restored.public()['error'])

    def test_http_routes_return_safe_metadata_and_reject_cross_origin_writes(self):
        class Handler(DdsWebRequestHandler):
            model_config = self.store
            def log_message(self, *args):
                pass

        server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            url = f'http://127.0.0.1:{server.server_port}/api/settings/model'
            with urlopen(url) as response:
                self.assertEqual(json.load(response)['source'], 'environment')
            body = json.dumps(self.payload()).encode()
            for headers, status in [({'Content-Type': 'application/json', 'Origin': 'https://outside.test'}, 403),
                                    ({'Content-Type': 'text/plain'}, 415)]:
                with self.assertRaises(HTTPError) as failure:
                    urlopen(Request(url, data=body, headers=headers))
                self.assertEqual(failure.exception.code, status)
            with urlopen(Request(url, data=body, headers={'Content-Type': 'application/json'})) as response:
                result = json.load(response)
                self.assertEqual(result['model'], 'updated-model')
                self.assertNotIn('environment-key', json.dumps(result))
            with urlopen(Request(url + '/reset', data=b'{}', headers={'Content-Type': 'application/json'})) as response:
                self.assertEqual(json.load(response)['model'], 'original-model')
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=2)


if __name__ == '__main__':
    unittest.main()
