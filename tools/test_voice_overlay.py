"""用合成的识别事件检查悬浮窗和最终文本的边界。"""
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch


SPEC = importlib.util.spec_from_file_location(
    'voice_stream', Path(__file__).resolve().parents[1] / 'scripts/voice_stream.py')
voice = importlib.util.module_from_spec(SPEC)
with patch.object(sys, 'path', [str(Path(SPEC.origin).parent), *sys.path]):
    SPEC.loader.exec_module(voice)


class VoiceOverlayTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        settings = patch.multiple(voice, STATE=Path(tmp.name), CONFIG=Path(tmp.name) / 'test.json')
        settings.start()
        self.addCleanup(settings.stop)
        self.service = voice.Service()
        self.request = dict(op='start', session=1, token='synthetic')

    @patch('subprocess.Popen')
    def test_opt_in_and_no_duplicate_for_desktop_shortcut(self, spawn):
        voice.Job(self.service, self.request).start_overlay()
        voice.CONFIG.write_text('{"voice_show_overlay": true}')
        for override in (dict(source='pad'), dict(file='sample.wav'), dict(session=0)):
            voice.Job(self.service, {**self.request, **override}).start_overlay()
        spawn.assert_not_called()

    def test_no_transcript_in_overlay_or_implicit_commit(self):
        job = self.service.job = voice.Job(self.service, self.request)
        job.overlay = Mock()
        job.overlay.stdin.closed = False
        job.backend = Mock()
        job.text = '未确认的草稿'
        with patch('os.write') as write:
            self.service.publish(job, 'recording', job.text, level=31)
            write.assert_called_once_with(job.overlay.stdin.fileno(), b'level\trecording\t31\n')
            write.side_effect = BrokenPipeError()
            self.service.publish(job, 'recognizing', job.text)
        job.overlay.stdin.close.assert_called()
        self.service.receive(job.backend, dict(event='final', token=job.token, text=''))
        self.assertEqual(self.service.latest['state'], 'error')
        self.assertFalse(self.service.latest['text'])
        self.assertTrue(self.service.clipboard_queue.empty())
