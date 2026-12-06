import configparser
from pathlib import Path
import unittest


class ClientConfigTest(unittest.TestCase):
    def test_distributed_ini_is_an_unconfigured_template(self):
        config = configparser.ConfigParser(interpolation=None)
        config.read(Path(__file__).resolve().parents[1] / "scripts/ToyStory2AP.ini", encoding="utf-8-sig")
        self.assertEqual(set(config.sections()), {"Archipelago", "Client"})
        self.assertEqual(dict(config["Archipelago"]), {"enabled": "false", "server": "", "slot": "", "password": ""})
        self.assertEqual(dict(config["Client"]), {"commandkey": "119", "coinlog": "false", "hintsmenu": "true"})
