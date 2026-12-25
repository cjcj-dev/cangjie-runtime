import pathlib
import unittest


CMAKE_FILE = (
    pathlib.Path(__file__).resolve().parents[1]
    / "libs"
    / "cmake"
    / "MakeCJNATIVEStdSharedLib.cmake"
)


class SharedLibLinkOrderTest(unittest.TestCase):
    def test_build_output_lib_dir_precedes_target_lib_and_cangjie_home(self):
        text = CMAKE_FILE.read_text(encoding="utf-8")
        build_lib = 'list(APPEND flags_to_compile "-L${CMAKE_BINARY_DIR}/lib/${output_std_cj_lib_dir}")'
        target_lib = "foreach(libpath ${CANGJIE_TARGET_LIB})"
        home_lib = 'list(APPEND flags_to_compile "-L$ENV{CANGJIE_HOME}/lib/${output_cj_lib_dir}")'

        build_idx = text.find(build_lib)
        target_idx = text.find(target_lib)
        home_idx = text.find(home_lib)

        self.assertNotEqual(build_idx, -1, f"missing {build_lib}")
        self.assertNotEqual(target_idx, -1, f"missing {target_lib}")
        self.assertNotEqual(home_idx, -1, f"missing {home_lib}")
        self.assertLess(
            build_idx,
            target_idx,
            "freshly built stdlib shared libs must precede CANGJIE_TARGET_LIB",
        )
        self.assertLess(
            build_idx,
            home_idx,
            "freshly built stdlib shared libs must precede CANGJIE_HOME/lib",
        )


if __name__ == "__main__":
    unittest.main()
