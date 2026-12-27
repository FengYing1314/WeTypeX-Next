"""合成 PCM 帧、受控的停止顺序和真实控制线程，不使用麦克风或模型。"""
import json
import os
from pathlib import Path
import shutil
import wave
import sys
import tempfile
import threading
import unittest
from unittest.mock import Mock, patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import local_voice
    import voice_stream as voice


class VoiceJobs(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        base = Path(temp.name)
        for mocked in (patch.multiple(voice, STATE=base, VOICE=base, CONFIG=base / 'config.json'),
                       patch.object(sys, 'path', [str(SCRIPTS), *sys.path]),
                       patch.object(local_voice, 'resolve_model', return_value=None)):
            mocked.start()
            self.addCleanup(mocked.stop)
        self.service = voice.Service()
        self.backend = Mock(broken=False, provider='local')
        self.backend.process.poll.return_value = None
        self.backend.ready.wait.return_value = True
        self.service.get_backend = Mock(return_value=self.backend)
        self.capture = Mock()
        self.capture.wait.return_value = 0
        self.capture.poll.return_value = None
        self.capture.stdout = tempfile.TemporaryFile()
        self.addCleanup(self.capture.stdout.close)
        self.pcm = []
        self.request = dict(op='start', token='synthetic', session=1, provider='local')
        self.backend.send.side_effect = self.reply

    def reply(self, message):
        if message['op'] == 'pcm':
            self.pcm.append(bytes.fromhex(message['data']))
            event = dict(event='partial', text='预览')
        elif message['op'] in ('finish', 'stop'):
            event = dict(event='final', text='完整')
        else:
            return
        self.service.receive(self.backend, dict(event, token='synthetic'))

    def transcribe(self, pcm, limit):
        self.capture.stdout.write(pcm)
        self.capture.stdout.seek(0)
        job = self.service.job = voice.Job(self.service, dict(self.request, op='transcribe',
                                                              file='sample.wav'))
        job.since -= 601  # 短文件解码很慢，实际运行时间不等于文件时长。
        with patch.object(voice, 'open_file_capture', return_value=self.capture), \
                patch.object(voice, 'FILE_PCM_BYTES', limit):
            job.run()
        self.assertTrue(job.done.is_set())
        self.assertEqual(self.service.latest['state'], 'final', self.service.latest.get('error'))
        return self.service.latest

    def test_resident_controller_tracks_native_voice_revision(self):
        root = voice.STATE / 'tree'
        for directory in ('scripts', 'cmake', 'src/backend'):
            (root / directory).mkdir(parents=True)
        shutil.copy(SCRIPTS.parent / 'cmake/voice-sources.txt', root / 'cmake')
        script = root / 'scripts/voice_stream.py'
        script.touch()
        native = root / 'src/backend/native_voice.cpp'
        with patch.dict(os.environ, WETYPE_VOICE_REVISION=''), patch.object(voice, '__file__', str(script)):
            native.write_text('old')
            before = voice.code_revision()
            native.write_text('new')
            self.assertNotEqual(before, voice.code_revision())

    def test_short_slow_file_reaches_eof(self):
        result = self.transcribe(bytes(1280), 1920)
        self.assertEqual(len(self.pcm), 2)
        self.assertFalse(result['truncated'] or result['limit_reached'])

    def test_exact_limit_and_last_frame_padding(self):
        result = self.transcribe(bytes(1200), 1280)
        self.assertEqual(len(self.pcm), 2)
        self.assertFalse(result['truncated'])
        self.assertEqual(len(self.pcm[-1]), 640)

    def test_excess_samples_report_partial_result(self):
        result = self.transcribe(bytes(1920), 1280)
        self.assertEqual(len(self.pcm), 2)
        self.assertTrue(result['truncated'] and result['limit_reached'])
        self.assertEqual(result['reason'], 'duration_limit')

    def test_enter_during_capture_wait_keeps_terminal_result(self):
        waiting, resume = threading.Event(), threading.Event()

        def wait(timeout):
            waiting.set()
            resume.wait(3)
            return 0

        self.capture.wait.side_effect = wait
        self.capture.stdout.write(bytes(640))
        self.capture.stdout.seek(0)
        job = self.service.job = voice.Job(self.service, self.request)
        with patch.object(voice, 'microphone_command', return_value=('test', ['fake'])), \
                patch.object(voice.subprocess, 'Popen', return_value=self.capture):
            worker = threading.Thread(target=job.run)
            worker.start()
            try:
                self.assertTrue(waiting.wait(2))
                result = self.service.request(dict(op='finish', token=job.token))
                self.assertEqual((result['state'], result['text']), ('final', '预览'))
                self.assertTrue(job.done.is_set())
            finally:
                resume.set()
                worker.join(3)
        self.assertFalse(worker.is_alive())
        self.service.publish(job, 'recognizing', '迟到的状态')
        self.service.receive(self.backend, dict(token=job.token, event='final', text='迟到的结果'))
        self.service.request(dict(op='finish', token=job.token))
        inbox = json.loads((voice.STATE / 'voice-inbox.json').read_bytes())
        self.assertEqual((inbox['state'], inbox['text']), ('final', '预览'))
        self.assertEqual(inbox['version'], result['version'])
        self.backend.process.kill.assert_called_once()

    def test_error_or_cancel_cannot_return_to_recording(self):
        for end in ('error', 'cancelled'):
            job = self.service.job = voice.Job(self.service, self.request)
            job.backend = self.backend
            if end == 'error':
                self.service.fail(job, 'test')
            else:
                self.service.request(dict(op='cancel', token=job.token))
            self.service.publish(job, 'recording')
            self.service.receive(self.backend, dict(token=job.token, event='final', text='late'))
            self.assertEqual(self.service.latest['state'], end)
            self.assertTrue(job.done.is_set())

    def test_early_native_result_is_not_complete(self):
        job = self.service.job = voice.Job(self.service, dict(self.request, file='test.wav'))
        job.backend = self.backend
        self.service.receive(self.backend, dict(token=job.token, event='final', text='部分'))
        self.assertTrue(self.service.latest['truncated'])
        self.assertFalse(self.service.latest['limit_reached'])
        self.assertEqual(self.service.latest['reason'], 'capture_stopped')

    def decode_file(self, samples):
        audio = voice.STATE / 'synthetic.wav'
        with wave.open(str(audio), 'wb') as stream:
            stream.setnchannels(1)
            stream.setsampwidth(2)
            stream.setframerate(16000)
            stream.writeframes(b'\x01\x00' * samples)
        job = self.service.job = voice.Job(self.service, dict(self.request, op='transcribe',
                                                              file=str(audio)))
        job.run()
        self.assertEqual(self.service.latest['state'], 'final', self.service.latest.get('error'))

    @unittest.skipUnless(shutil.which('ffmpeg'), '没有 FFmpeg')
    def test_real_file_decoder_end_of_stream(self):
        self.decode_file(480)
        self.assertEqual(b''.join(self.pcm), b'\x01\x00' * 480 + bytes(320))
        self.assertFalse(self.service.latest['truncated'])

    @unittest.skipUnless(shutil.which('ffmpeg'), '没有 FFmpeg')
    def test_file_limit_releases_blocked_decoder(self):
        # 剩余 PCM 超过管道容量，FFmpeg 不应在提交部分结果之前等待读端。
        with patch.object(voice, 'FILE_PCM_BYTES', 1280):
            self.decode_file(16000 * 90)
        self.assertEqual(len(self.pcm), 2)
        self.assertEqual(self.service.latest['reason'], 'duration_limit')
        self.assertTrue(self.service.latest['truncated'])
