"""Compare the drawing parity matrix with the catalog of the running worker."""

from __future__ import annotations

from typing import TYPE_CHECKING

import mcp_census
import mcp_drawing_matrix
from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


@acceptance_case(shared_worker=True, name="drawing_matrix_covers_the_live_catalog")
def check_catalog(case: NativeAcceptance) -> None:
    """Fail when a drawing tool of this worker has no parity row, or an absent capability shows.

    The generated document is compared by the static layer, which has the repository's doc
    folder; the replay fixtures carry only ci-scripts.

    Args:
        case: A fresh native-worker acceptance fixture.
    """
    data = mcp_drawing_matrix.load_data()
    census = mcp_census.load_census()
    problems = mcp_drawing_matrix.check_live(data, census, case.capabilities())
    case.assertEqual(problems, [], "\n".join(problems))
