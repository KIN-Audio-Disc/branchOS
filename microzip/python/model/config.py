"""MicroZip-SVDF v1.1 architecture description.

Single source of truth for shapes. The exporter, the integer reference and the
generated C headers all derive from this file, so a shape can only be wrong in
one place.

Two configurations are described:
  * `SVDF_600K`  -- the §12 first milestone, the one we build.
  * `SVDF_FULL`  -- the §6.4 full model, described for the memory report only.

Nothing here is trained. Weights are generated deterministically by the
exporter (§10) so that the whole system -- frontend, executor, decoder, memory
accounting, bit-exactness harness -- can be validated before training exists.
"""

from dataclasses import dataclass, field
from typing import List, Literal

# ---------------------------------------------------------------- frontend --

SAMPLE_RATE = 16000
FRAME_LEN = 400
FRAME_HOP = 160
FFT_SIZE = 512
MEL_BINS = 64


@dataclass(frozen=True)
class Block:
    """§6.2 core block."""

    name: str
    d_model: int
    units: int
    rank: int
    memory: int
    dw_kernel: int
    state_dtype: Literal["int8", "int16"]

    @property
    def state_elems(self) -> int:
        # §4.2: memory_size time steps of units*rank values.
        return self.units * self.rank * self.memory

    def weight_bytes(self) -> dict:
        d, u, r, m, k = self.d_model, self.units, self.rank, self.memory, self.dw_kernel
        time_w = u * r * m * (2 if self.state_dtype == "int16" else 1)
        return {
            "dw": k * d,  # int8 depthwise
            "svdf_feature": u * r * d,  # int8 -- mandatory, §4.2
            "svdf_time": time_w,
            "gate": d * u // 2,  # packed int4
            "proj_out": u * d // 2,  # packed int4
        }


@dataclass(frozen=True)
class Downsampler:
    """Causal dw Conv1D k5 s2 (int8) -> pointwise (s4) -> Hard-Swish. §6.4."""

    name: str
    in_ch: int
    out_ch: int
    kernel: int = 5

    def weight_bytes(self) -> dict:
        return {"dw": self.kernel * self.in_ch, "pw": self.in_ch * self.out_ch // 2}


@dataclass(frozen=True)
class Stem:
    """§6.3. SAME padding on both axes; causal (left-pad only) on time."""

    s0_out_ch: int = 32
    s0_kernel: tuple = (5, 5)
    s1_kernel: tuple = (5, 3)
    d_out: int = 96

    @property
    def s2_in(self) -> int:
        # 64 mel -> stride 2 -> 32 -> stride 2 -> 16 freq bins, s0_out_ch channels.
        return 16 * self.s0_out_ch

    def weight_bytes(self) -> dict:
        return {
            "s0": self.s0_kernel[0] * self.s0_kernel[1] * 1 * self.s0_out_ch,
            "s1": self.s1_kernel[0] * self.s1_kernel[1] * self.s0_out_ch,
            "s2": self.s2_in * self.d_out // 2,  # packed int4
        }


@dataclass(frozen=True)
class ModelConfig:
    name: str
    stem: Stem
    blocks: List[Block]
    downsamplers: List[Downsampler]
    vocab_size: int
    beam_width: int
    top_tokens: int = 8
    endpoint_classes: int = 3
    bridge_index: int = -1  # index into blocks of the context bridge

    @property
    def d_out(self) -> int:
        return self.blocks[self.bridge_index].d_model

    def head_bytes(self) -> dict:
        d = self.d_out
        return {
            "ctc": d * self.vocab_size // 2,  # packed int4, §7.2
            "endpoint": d * self.endpoint_classes // 2,  # §7.4
        }

    def weight_table(self) -> dict:
        """Bytes per section -- the §6.1 table, computed rather than asserted."""
        table = {"stem": sum(self.stem.weight_bytes().values())}
        for b in self.blocks:
            table[b.name] = sum(b.weight_bytes().values())
        for d in self.downsamplers:
            table[d.name] = sum(d.weight_bytes().values())
        for k, v in self.head_bytes().items():
            table[k] = v
        return table

    def neural_bytes(self) -> int:
        return sum(self.weight_table().values())

    def aux_bytes(self) -> int:
        """Biases, scales, shifts, precomputed weight sums (§4.1, §8.1)."""
        total = 0
        for b in self.blocks:
            # int32 bias for dw/svdf/gate/proj + per-channel mult+shift for dw
            total += 4 * (b.d_model + b.units + b.units + b.d_model)
            total += 8 * b.d_model  # dw per-channel multiplier + shift
            total += 4 * b.d_model  # dw weight sums, precomputed offline
            if b.state_dtype == "int8":
                total += 4 * b.units * b.rank  # arm_svdf_s8 kernel sums (§4.2)
        for d in self.downsamplers:
            total += 4 * (d.in_ch + d.out_ch) + 8 * d.in_ch + 4 * d.in_ch
        total += 4 * (self.stem.s0_out_ch * 2 + self.stem.s0_out_ch * 2 + self.stem.d_out)
        total += 8 * self.stem.s0_out_ch * 2
        total += 4 * self.stem.s0_out_ch  # S0 conv weight sums
        total += 4 * (self.vocab_size + self.endpoint_classes)
        return total

    def state_bytes(self) -> int:
        return sum(b.state_elems * (2 if b.state_dtype == "int16" else 1) for b in self.blocks)


def _stage(prefix, n, d, memories, ranks, k, dtype):
    return [
        Block(f"{prefix}{i}", d, d, ranks[i], memories[i], k, dtype) for i in range(n)
    ]


# ------------------------------------------------------- §12 600K milestone --

SVDF_600K = ModelConfig(
    name="MicroZip-SVDF-600K",
    stem=Stem(s0_out_ch=32, d_out=80),
    blocks=(
        _stage("a", 2, 80, [16, 16], [1, 1], 5, "int8")
        + _stage("b", 4, 128, [12, 16, 20, 24], [1, 1, 1, 1], 5, "int8")
        + _stage("c", 3, 160, [24, 32, 32], [1, 1, 2], 3, "int16")
        + [Block("bridge", 160, 160, 2, 40, 0, "int16")]
    ),
    downsamplers=[Downsampler("ds_ab", 80, 128), Downsampler("ds_bc", 128, 160)],
    vocab_size=384,
    beam_width=4,
)

# ------------------------------------------------------------ §6.4 full v1.1 --

SVDF_FULL = ModelConfig(
    name="MicroZip-SVDF-v1.1",
    stem=Stem(s0_out_ch=32, d_out=96),
    blocks=(
        _stage("a", 2, 96, [16, 16], [1, 1], 5, "int8")
        + _stage("b", 5, 144, [12, 16, 20, 24, 24], [1] * 5, 5, "int8")
        + _stage("c", 4, 192, [24, 32, 32, 32], [1, 1, 1, 2], 3, "int16")
        + [Block("bridge", 192, 192, 2, 40, 0, "int16")]
    ),
    downsamplers=[Downsampler("ds_ab", 96, 144), Downsampler("ds_bc", 144, 192)],
    vocab_size=517,
    beam_width=6,
)

# ------------------------------------------------- keyword-spotting variant --
#
# Same block structure, same kernels, same executor -- only the widths and the
# head differ. It exists because a closed vocabulary is trainable in hours by
# distilling an existing Speech Commands teacher, where open-vocabulary
# dictation needs the full §9 program. The head is a classifier over the
# teacher's own label set rather than a CTC vocabulary, so `vocab_size` here
# counts keywords, not wordpieces.

SVDF_KWS = ModelConfig(
    name="MicroZip-SVDF-KWS",
    stem=Stem(s0_out_ch=32, d_out=64),
    blocks=(
        _stage("a", 2, 64, [16, 16], [1, 1], 5, "int8")
        + _stage("b", 3, 96, [12, 16, 20], [1, 1, 1], 5, "int8")
        + _stage("c", 2, 128, [24, 32], [1, 1], 3, "int16")
        + [Block("bridge", 128, 128, 2, 32, 0, "int16")]
    ),
    downsamplers=[Downsampler("ds_ab", 64, 96), Downsampler("ds_bc", 96, 128)],
    vocab_size=36,  # 35 Speech Commands v2 keywords + silence
    beam_width=1,   # argmax + smoothing; no beam search for a classifier
)

CONFIGS = {c.name: c for c in (SVDF_600K, SVDF_FULL, SVDF_KWS)}


def stage_of(cfg: ModelConfig, block: Block) -> str:
    if block.name == "bridge":
        return "bridge"
    return {"a": "A", "b": "B", "c": "C"}[block.name[0]]


if __name__ == "__main__":  # quick sanity print, `python -m model.config`
    for cfg in CONFIGS.values():
        print(f"{cfg.name}: neural={cfg.neural_bytes()/1024:.1f} KiB "
              f"aux={cfg.aux_bytes()/1024:.1f} KiB state={cfg.state_bytes()/1024:.1f} KiB")
