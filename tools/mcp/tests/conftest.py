import sys
from pathlib import Path

import pytest

sys.path[:0] = [str(Path(__file__).parent), str(Path(__file__).parent.parent)]

from simulator import Simulator  # noqa: E402

from mayhem_mcp.device import PortaPack  # noqa: E402


@pytest.fixture(params=["new", "old"])
def sim(request):
    """The simulated device, once for each kind of firmware."""
    return Simulator(new=request.param == "new")


@pytest.fixture
def connect():
    made = []

    def make(sim, **options):
        pp = PortaPack(sim.port, **{"idle_seconds": 0, **options})
        made.append(pp)
        return pp

    yield make
    for pp in made:
        pp.close()
