import unittest

from ice_evidence import trial_routes, valid_route


class EvidenceTest(unittest.TestCase):
    a = 'QINFO  : ViewerTests::livePreparation() ICE "host/udp 10.0.0.1:41 -> 10.0.0.2:42"\n'
    b = "ICE host/udp 10.0.0.2:42 -> 10.0.0.1:41\r\n"
    c = 'ICE "host+prflx/tcp 10.0.0.1:51 -> redacted-ip.invalid:52"\n'
    d = "ICE prflx+host/tcp 10.0.0.2:52 -> 10.0.0.1:51\r\n"

    def test_history(self):
        self.assertEqual(trial_routes(self.a, self.b), ["host/udp"])
        self.assertEqual(trial_routes(self.a + self.c, self.b + self.d),
                         ["host/udp", "host+prflx/tcp"])

    def test_no_false_pair(self):
        cases = [
            (self.c, self.d),
            (self.a, self.b + self.d),
            (self.a + self.c, self.b),
            (self.a + self.c, self.b + self.d.replace("52", "53")),
            (self.a + self.c, self.b + self.d.replace("10.0.0.1", "10.0.0.3")),
            (self.a + self.c, self.b + self.d.replace("prflx+host", "host+prflx")),
            (self.a + self.c, self.b + self.d.replace("tcp", "udp")),
            (self.a + self.c, self.b + self.d.replace("10.0.0.2", "redacted-ip.invalid")),
            (self.a + self.c.replace("prflx", "host"), self.b + self.d.replace("prflx", "host")),
            (self.a + self.c.replace("host+", "private+"), self.b + self.d),
        ]
        for a, b in cases:
            with self.subTest(a=a, b=b), self.assertRaises(ValueError):
                trial_routes(a, b)

    def test_allowlist(self):
        for a in ["host", "relay", "prflx", "srflx"]:
            for b in ["", "+host", "+relay", "+prflx", "+srflx"]:
                for transport in ["udp", "tcp", "tls"]:
                    self.assertTrue(valid_route(a + b + "/" + transport))
        for code in ("", "host+prflx+relay/udp", "host/tcp\n", "host/udp extra",
                     "host/udp:55", "a/b", "host+/udp", "prflx/unknown"):
            self.assertFalse(valid_route(code))


if __name__ == "__main__":
    unittest.main()
