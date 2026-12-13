#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Proof-guided, persistent Neural Linker vertical slice."""

from .core import (
    CONTRACTS,
    FEATURE_COUNT,
    LinkTask,
    PolicyModel,
    SearchResult,
    benchmark_held_out,
    learn_task,
    load_task,
    make_initial_payload,
    train_policy,
    verify_knowledge_entry,
)

__all__ = (
    "CONTRACTS",
    "FEATURE_COUNT",
    "LinkTask",
    "PolicyModel",
    "SearchResult",
    "benchmark_held_out",
    "learn_task",
    "load_task",
    "make_initial_payload",
    "train_policy",
    "verify_knowledge_entry",
)
