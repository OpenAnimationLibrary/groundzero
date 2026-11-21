"""Qualify the deformer FX profile and the deformer tools on the worker (contract w6-deformers)."""

from __future__ import annotations

from typing import TYPE_CHECKING

from mcp_case import acceptance_case
from mcp_fx_authoring_cases import presets_cover_native_types

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DEFORMER_TYPES = (
    "STD_envelopeDeformerFx",
    "STD_envelopeDeformerPlusFx",
    "STD_curveDeformerFx",
    "STD_freeFormDeformerFx",
    "STD_boneDeformerFx",
    "STD_shapeAwareDeformerFx",
    "STD_deformerStackFx",
)


@acceptance_case
def deformer_presets_render_copy_and_reopen(case: NativeAcceptance) -> None:
    """Warp the raster artwork with four deformer types, copy each by preset and reopen."""
    presets_cover_native_types(case, DEFORMER_TYPES[:4])


@acceptance_case
def deformer_stack_presets_render_copy_and_reopen(case: NativeAcceptance) -> None:
    """Warp the raster artwork with bone, shape-aware and stack deformers; copy and reopen."""
    presets_cover_native_types(case, DEFORMER_TYPES[4:])
