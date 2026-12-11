import unittest
from pathlib import Path

WORKFLOW = Path(__file__).resolve().parents[2] / ".github/workflows/sanitizers.yml"


def job_steps():
    text = WORKFLOW.read_text(encoding="utf-8")
    steps_block = text.split("    steps:\n", 1)[1]
    steps = []
    current = []
    for line in steps_block.splitlines():
        if line.startswith("      - "):
            if current:
                steps.append("\n".join(current))
            current = [line]
        elif current:
            current.append(line)
    if current:
        steps.append("\n".join(current))
    return steps


class SanitizersWorkflowTests(unittest.TestCase):
    def test_build_steps_have_ids_and_continue_on_error(self):
        steps = job_steps()
        build_step = next(step for step in steps if "cmake --build build -- -k 0" in step)
        libs_step = next(step for step in steps if "cmake --build build --target libs -- -k 0" in step)

        self.assertIn("id: build\n", build_step)
        self.assertIn("continue-on-error: true", build_step)
        self.assertIn("if: ${{ !cancelled() && steps.configure.outcome == 'success' }}", build_step)

        self.assertIn("id: build-libs\n", libs_step)
        self.assertIn("continue-on-error: true", libs_step)
        self.assertIn("if: ${{ !cancelled() && steps.configure.outcome == 'success' }}", libs_step)

    def test_build_outcome_verification_step_runs_after_upload(self):
        steps = job_steps()
        build_index = next(index for index, step in enumerate(steps) if "id: build\n" in step)
        libs_index = next(index for index, step in enumerate(steps) if "id: build-libs\n" in step)
        upload_index = next(index for index, step in enumerate(steps) if "uses: actions/upload-artifact@v7" in step)
        verify_indices = [
            index for index, step in enumerate(steps)
            if "steps.build.outcome != 'success'" in step and "steps.build-libs.outcome != 'success'" in step
        ]

        self.assertEqual(len(verify_indices), 1)
        verify_index = verify_indices[0]
        self.assertLess(build_index, verify_index)
        self.assertLess(libs_index, verify_index)
        self.assertLess(upload_index, verify_index)

        verify_step = steps[verify_index]
        self.assertIn(
            "if: ${{ !cancelled() && steps.configure.outcome == 'success' && (steps.build.outcome != 'success' || steps.build-libs.outcome != 'success') }}",
            verify_step,
        )
        self.assertIn("BUILD_OUTCOME: ${{ steps.build.outcome }}", verify_step)
        self.assertIn("BUILD_LIBS_OUTCOME: ${{ steps.build-libs.outcome }}", verify_step)
        self.assertNotIn("steps.build.conclusion", verify_step)
        self.assertNotIn("steps.build-libs.conclusion", verify_step)
        self.assertIn("exit 1", verify_step)


if __name__ == "__main__":
    unittest.main()
