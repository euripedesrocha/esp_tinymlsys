import pytest
from pytest_embedded import Dut
from pytest_embedded_idf.utils import idf_parametrize


@pytest.mark.supported_targets
@idf_parametrize("target", ["esp32s3"], indirect=["target"])
def test_periodic_blink(dut: Dut) -> None:
    count = int(dut.expect(r"Blink limit: (\d+) toggles").group(1))
    observed_toggles = min(count, 8) if count else 8
    for tick in range(1, observed_toggles + 1):
        state = "on" if tick % 2 else "off"
        dut.expect_exact(f"LED {state} on periodic-blink, tick {tick}", timeout=5)

    if count:
        dut.expect_exact("Periodic pipeline completed", timeout=30)
        dut.expect_exact("Returned from app_main()", timeout=10)
