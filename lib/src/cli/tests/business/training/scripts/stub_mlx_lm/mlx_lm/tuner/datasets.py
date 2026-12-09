"""The stub's `mlx_lm.tuner.datasets`: a ChatDataset that hands a line's
`tools` to the template, as mlx-lm's does -- or, with STUB_MLX_NO_TOOLS set,
one from before it did, which train_mlx.py must refuse a tools-bearing
dataset over (61b)."""

import os


class _ChatDatasetWithDefinitions:
    def __init__(self, data, tokenizer):
        self._data = data
        self._tokenizer = tokenizer

    def process(self, d):
        return self._tokenizer.apply_chat_template(d["messages"], tools=d.get("tools", None))


class _ChatDatasetMessagesOnly:
    def __init__(self, data, tokenizer):
        self._data = data
        self._tokenizer = tokenizer

    def process(self, d):
        return self._tokenizer.apply_chat_template(d["messages"])


ChatDataset = (
    _ChatDatasetMessagesOnly if os.environ.get("STUB_MLX_NO_TOOLS") else _ChatDatasetWithDefinitions
)
