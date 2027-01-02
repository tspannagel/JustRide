"""Tests for nas/justride_nas.py against tools/web_dev.py's sample backend as the head unit,
which is switched off and on during a test.

  python3 -m unittest discover -s test/tools
"""
import gzip
import http.client
import http.server
import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import unittest
import unittest.mock

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'nas'))
import justride_nas as nas  # noqa: E402
import web_dev  # noqa: E402

PLAN = b'{"v":2,"setup":{},"sessions":[]}'
ZWO = b'<workout_file><name>Queued</name><workout><SteadyState Duration="600" Power="0.6"/></workout></workout_file>'


class FakeDevice:
    """web_dev's sample backend on a fixed port that can be stopped and started again."""

    def __init__(self, sd):
        self.sd = sd
        self.httpd = http.server.ThreadingHTTPServer(('127.0.0.1', 0), web_dev.Handler)
        self.port = self.httpd.server_address[1]
        self._run()

    def _run(self):
        web_dev.Handler.data, web_dev.Handler.device = self.sd, None
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def off(self):
        self.httpd.shutdown()
        self.httpd.server_close()

    def on(self):
        self.httpd = http.server.ThreadingHTTPServer(('127.0.0.1', self.port), web_dev.Handler)
        self._run()

    def path(self, *p):
        return os.path.join(self.sd, *p)


class NasTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.template = tempfile.mkdtemp()
        web_dev.sample(os.path.join(cls.template, 'sd'))
        nas.FRESH_S = 1e9  # the tests sync explicitly

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.template)

    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        shutil.copytree(os.path.join(self.template, 'sd'), os.path.join(self.tmp, 'sd'))
        os.makedirs(os.path.join(self.tmp, 'www'))
        with gzip.open(os.path.join(self.tmp, 'www', 'index.html.gz'), 'wb') as f:
            f.write(b'<!doctype html><title>JustRide</title>')
        self.dev = FakeDevice(os.path.join(self.tmp, 'sd'))
        self.sync = nas.Sync(nas.Store(os.path.join(self.tmp, 'data')), nas.Device(f'127.0.0.1:{self.dev.port}', timeout=3))
        nas.Handler.sync, nas.Handler.www, nas.Handler.hosts = self.sync, os.path.join(self.tmp, 'www'), ('localhost',)
        self.httpd = http.server.ThreadingHTTPServer(('127.0.0.1', 0), nas.Handler)
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()
        self.sync.run_once()

    def tearDown(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        try:
            self.dev.off()
        except OSError:
            pass
        shutil.rmtree(self.tmp)

    def req(self, method, path, body=None, headers=None):
        c = http.client.HTTPConnection('127.0.0.1', self.httpd.server_address[1], timeout=10)
        h = {'Host': f'127.0.0.1:{self.httpd.server_address[1]}'}
        if method in ('POST', 'DELETE'):
            h['X-JustRide'] = '1'
        h.update(headers or {})
        c.request(method, path, body=body, headers=h)
        r = c.getresponse()
        out = r.status, r.read(), dict(r.getheaders())
        c.close()
        return out

    def dev_get(self, path):
        c = http.client.HTTPConnection('127.0.0.1', self.dev.port, timeout=10)
        c.request('GET', path, headers={'Host': '127.0.0.1'})
        out = c.getresponse().read()
        c.close()
        return out

    def info(self):
        return json.loads(self.req('GET', '/api/info')[1])['nas']

    # ---- online -----------------------------------------------------------------------------

    def test_mirror_matches_the_device(self):
        st, body, _ = self.req('GET', '/api/users')
        self.assertEqual(st, 200)
        self.assertEqual([u['name'] for u in json.loads(body)], ['Sam', 'Alex'])
        rides = json.loads(self.req('GET', '/api/rides')[1])
        on_device = sorted(f'u1/{f}' for f in os.listdir(self.dev.path('rides', 'u1')))
        self.assertEqual(sorted(r['name'] for r in rides), on_device)
        st, body, _ = self.req('GET', '/rides/u1/summary.csv')
        with open(self.dev.path('rides', 'u1', 'summary.csv'), 'rb') as f:
            self.assertEqual(body, f.read())
        names = {w['name'] for w in json.loads(self.req('GET', '/api/workouts')[1])}
        self.assertEqual(names, {f for f in os.listdir(self.dev.path('workouts'))})
        info = json.loads(self.req('GET', '/api/info')[1])
        self.assertEqual(info['project'], 'justride')
        self.assertEqual(info['upload_s'], 300)  # the device's own window, asked live
        self.assertEqual((info['nas']['online'], info['nas']['live'], info['nas']['pending']), (True, True, 0))

    def test_uploads_go_through_to_the_device(self):
        fw = bytearray(0x100)
        fw[0] = 0xE9
        fw[0x30:0x36] = b'v9.9.9'
        fw[0x50:0x58] = b'justride'
        st, body, _ = self.req('POST', '/ota', bytes(fw))
        self.assertEqual((st, body), (200, b'OK, restarting'))
        self.assertEqual(json.loads(self.req('GET', '/api/info')[1])['version'], 'v9.9.9')
        fw[0x50:0x58] = b'other\0\0\0'
        self.assertEqual(self.req('POST', '/ota', bytes(fw)), (400, b'not a JustRide firmware', unittest.mock.ANY))
        page = b'x' * 100000  # more than one chunk
        self.assertEqual(self.req('POST', '/www/stats/app.js.gz', page)[:2], (200, b'saved'))
        with open(self.dev.path('www', 'stats', 'app.js.gz'), 'rb') as f:
            self.assertEqual(f.read(), page)
        self.assertEqual(self.req('POST', '/ota', b'')[0], 400)

    def test_online_writes_go_straight_to_the_device(self):
        st, body, _ = self.req('POST', '/plans/u1.json', PLAN)
        self.assertEqual((st, body), (200, b'saved'))  # the device's answer
        with open(self.dev.path('plans', 'u1.json'), 'rb') as f:
            self.assertEqual(f.read(), PLAN)
        self.assertEqual(self.req('GET', '/plans/u1.json')[1], PLAN)
        st, body, _ = self.req('POST', '/api/users', json.dumps({'action': 'edit', 'id': 'u1', 'ftp_w': 260}).encode())
        self.assertEqual(st, 200)
        self.assertEqual(json.loads(self.req('GET', '/api/users')[1])[0]['ftp_w'], 260)

    def test_changes_on_the_device_are_pulled(self):
        with open(self.dev.path('workouts', 'New one.zwo'), 'wb') as f:
            f.write(ZWO)
        os.remove(self.dev.path('workouts', 'endurance_60.zwo'))
        os.rename(self.dev.path('rides', 'u1', sorted(os.listdir(self.dev.path('rides', 'u1')))[0]),
                  self.dev.path('rides', 'u1', '2099-01-01_0000.csv'))  # a re-dated ride
        self.sync.run_once()
        names = {w['name'] for w in json.loads(self.req('GET', '/api/workouts')[1])}
        self.assertIn('New one.zwo', names)
        self.assertNotIn('endurance_60.zwo', names)
        self.assertEqual(self.req('GET', '/workouts/New%20one.zwo')[1], ZWO)
        rides = sorted(r['name'] for r in json.loads(self.req('GET', '/api/rides')[1]))
        self.assertEqual(rides, sorted(f'u1/{f}' for f in os.listdir(self.dev.path('rides', 'u1'))))

    def test_workouts_mirrored_before_rides(self):
        """A failing ride download must not keep the workouts out of the mirror."""
        shutil.rmtree(os.path.join(self.tmp, 'data', 'mirror', 'workouts'))
        self.sync.store.state['meta'].clear()
        orig = self.sync.dev.request

        def flaky(method, path, *a, **kw):
            if path.startswith('/rides/'):
                raise nas.DeviceError('timed out')
            return orig(method, path, *a, **kw)
        self.sync.dev.request = flaky
        self.sync.run_once()
        names = {w['name'] for w in json.loads(self.req('GET', '/api/workouts')[1])}
        self.assertEqual(names, set(os.listdir(self.dev.path('workouts'))))

    def test_ride_pull_order_and_one_slow_file(self):
        """summary/bests first, FIT files last; one timed-out file doesn't stop the others."""
        shutil.rmtree(os.path.join(self.tmp, 'data', 'mirror', 'rides'))
        self.sync.store.state['meta'].clear()
        orig, asked, lost = self.sync.dev.request, [], []

        def slow_once(method, path, *a, **kw):
            if path.startswith('/rides/'):
                asked.append(path)
                if path.endswith('.csv') and not path.endswith(('summary.csv', 'bests.csv')) and not lost:
                    lost.append(path)
                    raise nas.DeviceError('timed out')
            return orig(method, path, *a, **kw)
        self.sync.dev.request = slow_once
        self.sync.run_once()
        kinds = [0 if p.endswith(('summary.csv', 'bests.csv')) else 2 if p.endswith('.fit') else 1 for p in asked]
        self.assertEqual(kinds, sorted(kinds))
        self.assertTrue(lost)
        self.assertTrue(self.info()['online'])
        mirrored = {p for p in asked if p != lost[0]}
        for p in mirrored:
            self.assertIsNotNone(self.sync.store.read(p[1:]), p)
        self.sync.run_once()  # the lost one comes next round
        self.assertIsNotNone(self.sync.store.read(lost[0][1:]))

    def test_cut_off_transfer_is_a_failed_file(self):
        """The device closing mid-file (IncompleteRead) is a lost file, not a bug that ends the round."""
        for head, body in ((b'Transfer-Encoding: chunked', b'1000\r\n' + b'x' * 100),
                           (b'Content-Length: 4096', b'x' * 100)):
            srv = socket.socket()
            srv.bind(('127.0.0.1', 0))
            srv.listen(1)

            def answer():
                c, _ = srv.accept()
                c.recv(65536)
                c.sendall(b'HTTP/1.1 200 OK\r\n' + head + b'\r\n\r\n' + body)
                c.close()
            threading.Thread(target=answer, daemon=True).start()
            dev = nas.Device(f'127.0.0.1:{srv.getsockname()[1]}', timeout=3)
            with self.assertRaises(nas.DeviceError) as e:
                dev.request('GET', '/rides/u1/x.csv')
            self.assertIn('IncompleteRead', str(e.exception))
            srv.close()

    def lossy(self, lost, info_dies=False):
        """The device loses the requests lost(path) picks; info_dies: then /api/info too. Returns the lost paths."""
        orig, gone = self.sync.dev.request, []

        def request(method, path, *a, **kw):
            if lost(path) or (info_dies and gone and path == '/api/info'):
                gone.append(path)
                raise nas.DeviceError('timed out')
            return orig(method, path, *a, **kw)
        self.sync.dev.request = request
        self.addCleanup(setattr, self.sync.dev, 'request', orig)
        return gone

    def forget_rides(self):
        shutil.rmtree(os.path.join(self.tmp, 'data', 'mirror', 'rides'))
        self.sync.store.state['meta'].clear()

    def test_lost_files_are_not_off(self):
        """Weak Wi-Fi: files fail, but /api/info answers. Still on; the round ends after ROUND_FAILS."""
        self.forget_rides()
        before = self.info()['last_sync']
        gone = self.lossy(lambda p: p.startswith('/rides/'))
        self.sync.store.state['last_sync'] = before - 1
        self.sync.run_once()
        n = self.info()
        self.assertEqual((n['online'], n['last_error'], n['last_sync']), (True, None, before - 1))
        self.assertLessEqual(len(gone), nas.ROUND_FAILS)
        # It stays like that: now it's worth telling, with the file
        self.sync.store.state['last_sync'] = 1
        self.sync.started = 0
        self.sync.run_once()
        n = self.info()
        self.assertTrue(n['online'])
        self.assertIn('/rides/', n['last_error'])

    def test_two_bad_files_dont_block_the_rest(self):
        self.forget_rides()
        bad = [f'rides/u1/{f}' for f in sorted(os.listdir(self.dev.path('rides', 'u1'))) if f[0] == '2' and f.endswith('.csv')][:2]
        self.lossy(lambda p: p[1:] in bad)
        self.sync.run_once()
        have = set(self.sync.store.files('rides'))
        want = {f'rides/u1/{f}' for f in os.listdir(self.dev.path('rides', 'u1'))}
        self.assertEqual(want - have, set(bad))

    def test_switched_off_during_a_round(self):
        self.forget_rides()
        gone = self.lossy(lambda p: p.startswith('/rides/'), info_dies=True)
        self.sync.run_once()
        self.assertFalse(self.info()['online'])
        self.assertEqual(len([p for p in gone if p.startswith('/rides/')]), 1)  # no waiting for file after file

    def test_lost_listing_is_asked_again(self):
        seen = []
        self.lossy(lambda p: p == '/api/rides' and not seen and not seen.append(p))
        self.sync.store.state['last_sync'] = 1
        self.sync.run_once()
        self.assertGreater(self.info()['last_sync'], 1)

    def test_lost_write_is_queued_not_off(self):
        self.lossy(lambda p: p == '/plans/u1.json')
        self.assertEqual(self.req('POST', '/plans/u1.json', PLAN)[0], 200)
        n = self.info()
        self.assertEqual((n['online'], n['pending']), (True, 1))

    def test_back_after_off_clears_the_reason(self):
        self.dev.off()
        self.sync.run_once()
        self.assertIsNotNone(self.info()['last_error'])
        self.dev.on()
        self.lossy(lambda p: p == '/api/rides')
        self.sync.run_once()
        n = self.info()
        self.assertEqual((n['online'], n['last_error']), (True, None))

    def test_one_lost_answer_is_not_off(self):
        """A head unit busy with BLE can lose one /api/info answer: that's not "off"."""
        orig, lost = self.sync.dev.request, []

        def once(method, path, *a, **kw):
            if path == '/api/info' and not lost:
                lost.append(path)
                raise nas.DeviceError('timed out')
            return orig(method, path, *a, **kw)
        self.sync.dev.request = once
        self.sync.run_once()
        self.assertEqual(lost, ['/api/info'])
        self.assertTrue(self.info()['online'])

    def test_unexpected_error_keeps_syncing(self):
        orig = self.sync.store.write
        self.sync.store.write = lambda rel, data: (_ for _ in ()).throw(PermissionError(13, 'Permission denied'))
        self.sync.run_once()  # must not raise: it would end the sync thread for good
        n = self.info()
        self.assertTrue(n['online'])
        self.assertIn('PermissionError', n['last_error'])
        self.sync.store.write = orig
        with open(self.dev.path('workouts', 'New one.zwo'), 'wb') as f:
            f.write(ZWO)
        self.sync.run_once()
        self.assertIsNone(self.info()['last_error'])
        self.assertIn('New one.zwo', {w['name'] for w in json.loads(self.req('GET', '/api/workouts')[1])})

    def test_empty_listing_keeps_the_files(self):
        """A listing without the rides (another SD card, a card error) must not cost the only other copy."""
        rides = self.sync.store.files('rides')
        self.assertGreater(len(rides), 3)
        os.rename(self.dev.path('rides'), self.dev.path('elsewhere'))
        os.mkdir(self.dev.path('rides'))
        self.sync.run_once()
        self.assertEqual(self.sync.store.files('rides'), [])
        trash = os.path.join(self.tmp, 'data', 'trash')
        day = os.path.join(trash, os.listdir(trash)[0])
        for rel in rides:
            self.assertTrue(os.path.isfile(os.path.join(day, rel)), rel)
        os.rename(day, os.path.join(trash, '2020-01-01'))
        self.sync.run_once()
        self.assertEqual(os.listdir(trash), [])

    def test_failed_listing_changes_nothing(self):
        before = self.sync.store.files('rides')
        orig = self.sync.dev.request
        self.sync.dev.request = lambda m, p, *a, **kw: (
            (500, b"SD card can't be read") if p == '/api/rides' else orig(m, p, *a, **kw))
        self.sync.run_once()
        self.assertEqual(self.sync.store.files('rides'), before)

    def test_short_file_is_not_kept(self):
        rel = next(r for r in self.sync.store.files('rides') if '_' in r)
        whole = self.sync.store.read(rel)
        self.sync.store.state['meta'].pop(rel)
        orig = self.sync.dev.request
        self.sync.dev.request = lambda m, p, *a, **kw: (
            (200, whole[:100]) if p == '/' + rel else orig(m, p, *a, **kw))
        with unittest.mock.patch('builtins.print'):
            self.sync.run_once()
        self.assertEqual(self.sync.store.read(rel), whole)
        self.sync.dev.request = orig
        self.sync.run_once()
        self.assertIn(rel, self.sync.store.state['meta'])

    def test_reads_dont_wait_for_the_device(self):
        """Neither for a sync round nor for a write on its way to the device."""
        entered, go = threading.Event(), threading.Event()
        orig = self.sync.dev.request

        def slow(method, path, *a, **kw):
            if method == 'POST' or path == '/api/info':
                entered.set()
                go.wait(10)
            return orig(method, path, *a, **kw)
        self.sync.dev.request = slow
        try:
            with unittest.mock.patch.object(nas, 'FRESH_S', -1):
                self.assertEqual(self.req('GET', '/api/users')[0], 200)
            self.assertFalse(entered.is_set())
            self.assertTrue(self.sync.wake.is_set())  # the sync thread does it
            answers = []
            for path, body in (('/workouts/Slow.zwo', ZWO), ('/api/users', b'{"action":"select","id":"u2"}')):
                entered.clear()
                go.clear()
                t = threading.Thread(target=lambda p=path, b=body: answers.append(self.req('POST', p, b)[0]))
                t.start()
                self.assertTrue(entered.wait(5))
                self.assertEqual(self.req('GET', '/api/workouts')[0], 200)
                self.assertEqual(self.req('GET', '/api/users')[0], 200)
                self.assertEqual(answers, answers[:0] if path.startswith('/w') else [200])
                go.set()
                t.join()
            self.assertEqual(answers, [200, 200])
        finally:
            go.set()

    def test_write_during_a_round_is_not_undone(self):
        """The round's listing is older than a write made while it runs."""
        orig = self.sync.dev.request

        def request(method, path, *a, **kw):
            out = orig(method, path, *a, **kw)
            if method == 'GET' and path == '/api/workouts':
                self.assertEqual(self.req('POST', '/workouts/Meanwhile.zwo', ZWO)[0], 200)
                self.assertEqual(self.req('DELETE', '/workouts/endurance_60.zwo')[0], 200)
            return out
        self.sync.dev.request = request
        self.sync.run_once()
        self.sync.dev.request = orig
        for _ in range(2):
            names = {w['name'] for w in json.loads(self.req('GET', '/api/workouts')[1])}
            self.assertIn('Meanwhile.zwo', names)
            self.assertNotIn('endurance_60.zwo', names)
            self.sync.run_once()

    # ---- offline ----------------------------------------------------------------------------

    def test_offline_reads_and_queued_writes(self):
        self.dev.off()
        self.sync.run_once()
        self.assertFalse(self.info()['online'])
        self.assertEqual(self.req('GET', '/api/users')[0], 200)  # from the mirror
        self.assertEqual(self.req('GET', '/rides/u1/summary.csv')[0], 200)

        self.assertEqual(self.req('POST', '/plans/u1.json', PLAN)[:2], (200, b'queued: the head unit gets it when it is on'))
        self.assertEqual(self.req('POST', '/workouts/Queued.zwo', ZWO)[0], 200)
        self.assertEqual(self.req('DELETE', '/workouts/endurance_60.zwo')[0], 200)
        self.assertEqual(self.req('GET', '/plans/u1.json')[1], PLAN)  # the app sees its own writes
        names = {w['name'] for w in json.loads(self.req('GET', '/api/workouts')[1])}
        self.assertIn('Queued.zwo', names)
        self.assertNotIn('endurance_60.zwo', names)
        self.assertEqual(self.info()['pending'], 3)

        # Rider switch and edits are queued and shown at once; add/delete need the device
        st, body, _ = self.req('POST', '/api/users', b'{"action":"select","id":"u2"}')
        self.assertEqual(st, 200)
        self.assertEqual([u['active'] for u in json.loads(body)], [False, True])
        st, body, _ = self.req('POST', '/api/users', b'{"action":"edit","id":"u1","ftp_w":250}')
        self.assertEqual(st, 200)
        users = json.loads(self.req('GET', '/api/users')[1])
        self.assertEqual((users[0]['ftp_w'], users[0]['ftp_known'], users[1]['active']), (250, True, True))
        self.assertEqual(self.req('POST', '/api/users', b'{"action":"edit","id":"u1","ftp_w":9999}')[0], 400)
        self.assertEqual(self.req('POST', '/api/users', b'{"action":"select","id":"u9"}')[0], 400)
        st, body, _ = self.req('POST', '/api/users', b'{"action":"add","name":"Kim"}')
        self.assertEqual(st, 503)
        self.assertIn(b"isn't answering", body)
        self.assertEqual(self.info()['pending'], 5)
        st, body, _ = self.req('POST', '/ota', b'x' * 10)
        self.assertEqual(st, 503)  # an update needs the head unit (and someone at it)
        info = json.loads(self.req('GET', '/api/info')[1])
        self.assertEqual((info['upload_s'], info['nas']['live']), (0, False))

        self.dev.on()
        self.sync.run_once()
        self.assertEqual(self.info(), {**self.info(), 'online': True, 'pending': 0})
        with open(self.dev.path('plans', 'u1.json'), 'rb') as f:
            self.assertEqual(f.read(), PLAN)
        with open(self.dev.path('workouts', 'Queued.zwo'), 'rb') as f:
            self.assertEqual(f.read(), ZWO)
        self.assertFalse(os.path.exists(self.dev.path('workouts', 'endurance_60.zwo')))
        users = json.loads(self.dev_get('/api/users'))
        self.assertEqual((users[0]['ftp_w'], users[1]['active']), (250, True))
        # and nothing came back from the pull that undoes it
        names = {w['name'] for w in json.loads(self.req('GET', '/api/workouts')[1])}
        self.assertIn('Queued.zwo', names)
        self.assertNotIn('endurance_60.zwo', names)

    def test_queue_survives_a_restart(self):
        self.dev.off()
        self.sync.run_once()
        self.req('POST', '/plans/u1.json', PLAN)
        # A new service on the same data folder (container restart)
        self.sync = nas.Sync(nas.Store(os.path.join(self.tmp, 'data')), nas.Device(f'127.0.0.1:{self.dev.port}', timeout=3))
        nas.Handler.sync = self.sync
        self.assertEqual(self.info()['pending'], 1)
        self.dev.on()
        self.sync.run_once()
        with open(self.dev.path('plans', 'u1.json'), 'rb') as f:
            self.assertEqual(f.read(), PLAN)

    def test_conflict_nas_wins_device_copy_kept(self):
        with open(self.dev.path('plans', 'u1.json'), 'wb') as f:
            f.write(b'{"v":2,"from":"before"}')
        self.sync.run_once()
        self.dev.off()
        self.sync.run_once()
        self.req('POST', '/plans/u1.json', PLAN)
        with open(self.dev.path('plans', 'u1.json'), 'wb') as f:  # edited on the device directly meanwhile
            f.write(b'{"v":2,"from":"device"}')
        self.dev.on()
        self.sync.run_once()
        with open(self.dev.path('plans', 'u1.json'), 'rb') as f:
            self.assertEqual(f.read(), PLAN)
        kept = os.listdir(os.path.join(self.tmp, 'data', 'conflicts'))
        self.assertEqual(len(kept), 1)
        with open(os.path.join(self.tmp, 'data', 'conflicts', kept[0]), 'rb') as f:
            self.assertEqual(f.read(), b'{"v":2,"from":"device"}')

    def test_plan_edited_only_on_the_device_is_taken(self):
        self.req('POST', '/plans/u1.json', PLAN)
        with open(self.dev.path('plans', 'u1.json'), 'wb') as f:
            f.write(b'{"v":2,"from":"device"}')
        self.sync.run_once()
        self.assertEqual(self.req('GET', '/plans/u1.json')[1], b'{"v":2,"from":"device"}')
        self.assertEqual(os.listdir(os.path.join(self.tmp, 'data', 'conflicts')), [])

    # ---- the service's own rules --------------------------------------------------------------

    def test_host_and_csrf_checks(self):
        self.assertEqual(self.req('GET', '/api/users', headers={'Host': 'evil.example'})[0], 403)
        self.assertEqual(self.req('GET', '/api/users', headers={'Host': 'localhost:8080'})[0], 200)
        c = http.client.HTTPConnection('127.0.0.1', self.httpd.server_address[1], timeout=5)
        c.request('POST', '/plans/u1.json', body=PLAN)  # no X-JustRide
        self.assertEqual(c.getresponse().status, 403)
        c.close()
        self.assertEqual(self.req('POST', '/workouts/..%2Fx.zwo', ZWO)[0], 400)
        self.assertEqual(self.req('POST', '/plans/../x.json', PLAN)[0], 400)
        self.assertEqual(self.req('GET', '/rides/u1/..%2F..%2Fstate.json')[0], 400)

    def test_web_app_files_pre_gzipped(self):
        st, body, h = self.req('GET', '/stats/')
        self.assertEqual((st, h.get('Content-Encoding')), (200, 'gzip'))
        self.assertIn(b'JustRide', gzip.decompress(body))
        self.assertEqual(self.req('GET', '/')[0], 302)


if __name__ == '__main__':
    unittest.main()
