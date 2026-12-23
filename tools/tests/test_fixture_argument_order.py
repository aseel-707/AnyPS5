import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


FIXTURES = Path(__file__).resolve().parents[2] / "core" / "libs" / "tests"


def between(file, scope, left, right):
    body = (FIXTURES / file).read_text(encoding="utf-8").split(scope, 1)[1]
    return body.split(left, 1)[1].split(right, 1)[0]


class FixtureArgumentOrder(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cxx = os.environ.get("CXX") or shutil.which("c++") or shutil.which("g++") or shutil.which("clang++") or shutil.which("cl")
        if not cxx:
            raise unittest.SkipTest("no host C++ compiler available")
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        out = Path(cls.temp.name)
        cls.exe = out / ("probe.exe" if os.name == "nt" else "probe")
        jxr = between("GuestJxrPredict.cpp", "void TestUpdates()", "format, 1);", "updatePredInfo_nid_postfix(")
        save = between("GuestSaveDataMountStatus.cpp", "void CheckBackupGuestErrors()", "ClearFailingStep();", "SaveDataMountInfo info")
        time = between("GuestTimeConversion.cpp", "void CheckRegionZones()", "GuestTm normalized = local;", "GuestTm unknown = local;")
        probe = out / "probe.cpp"
        probe.write_text(r"""
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
void JxrPredictFillMacroblock_nid_no_patch(void*, std::uint32_t seed, std::uint8_t index) {
    std::printf("%u:%u\n", unsigned(seed), unsigned(index));
}
void jxr() {
    unsigned char macroblock[1]{};
    std::uint32_t seed = 1;
""" + jxr + r"""
}
struct SaveDataEvent { int error_code{}; };
constexpr int SaveDataErrorInternal = -1;
int sceSaveDataGetEventResult(void*, SaveDataEvent* event) { event->error_code = 42; return 0; }
void Check(bool condition, const std::string& message) { if (!condition) std::puts(message.c_str()); }
void save() {
""" + save + r"""
}
struct GuestTm { long tm_gmtoff{}; int tm_wday{}, tm_yday{}; };
bool Equal(const GuestTm&, const GuestTm&) { return false; }
long long mktime_nid_postfix(GuestTm* value) {
    static int calls = 0;
    value->tm_gmtoff = 99;
    return ++calls == 1 ? 41 : 82;
}
void timeProbe() {
    const char* zone = "fixture";
    long long timer = 0;
    GuestTm local{17}, normalized = local;
""" + time + r"""
}
int main(int argc, char** argv) {
    std::signal(SIGABRT, [](int) { std::_Exit(97); });
    if (argc != 2) return 2;
    switch (*argv[1]) {
    case 'j': jxr(); break;
    case 's': save(); break;
    case 't': timeProbe(); break;
    default: return 2;
    }
}
""", encoding="utf-8")
        if Path(cxx).stem.lower() in {"cl", "clang-cl"}:
            cmd = [cxx, "/nologo", "/std:c++20", "/EHsc", "/Fe" + str(cls.exe), str(probe)]
        else:
            cmd = [cxx, "-std=c++20", "-O2", str(probe), "-o", str(cls.exe)]
        subprocess.run(cmd, cwd=out, check=True)

    def probe(self, case):
        return subprocess.run([self.exe, case], capture_output=True, text=True, timeout=10)

    def test_jxr_index_uses_current_seed(self):
        result = self.probe("j")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout.strip(), "2:2")

    def test_save_failure_prints_observed_error(self):
        result = self.probe("s")
        self.assertEqual(result.returncode, 0)
        self.assertTrue(result.stdout.strip().endswith("got 42"), result.stdout)

    def test_time_failure_prints_failed_call_and_original_offset(self):
        result = self.probe("t")
        self.assertEqual(result.returncode, 97)
        self.assertIn("(offset 17): got 41", result.stderr)


if __name__ == "__main__":
    unittest.main()
