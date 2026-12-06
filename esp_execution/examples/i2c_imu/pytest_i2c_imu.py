import pytest
from pytest_embedded import Dut
from pytest_embedded_idf.utils import idf_parametrize


@pytest.mark.supported_targets
@idf_parametrize("target", ["esp32s3"], indirect=["target"])
def test_imu_acquisition(dut: Dut) -> None:
    count = int(dut.expect(r"Acquisition limit: (\d+) batches").group(1))
    observed_batches = min(count, 4) if count else 4
    for batch in range(1, observed_batches + 1):
        dut.expect(rf"Batch {batch}: \d+ bytes, gyro X -?\d+ on imu", timeout=15)

    if count:
        dut.expect_exact(f"IMU acquisition completed: {count} batches", timeout=30)
        dut.expect_exact("Returned from app_main()", timeout=10)
