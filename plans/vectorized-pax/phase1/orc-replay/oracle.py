#!/usr/bin/env python3
"""Compute replay expectations from a CTID-ordered SQL COPY export."""
import re
import sys
from pathlib import Path

MASK = (1 << 64) - 1


def hidden(offset, rows, delete_mode):
    if delete_mode == 1:
        return offset % 31 < 4 or offset + 8 >= rows
    if delete_mode == 2:
        return 31 <= offset < 8000 or offset + 8 >= rows
    if delete_mode == 3:
        return True
    return False


def expected_lines(lines, wide, delete_mode):
    count = 0
    digest = 14695981039346656037
    for offset, line in enumerate(lines):
        ctid, *values = line.split("\t")
        block, item = map(int, re.fullmatch(r"\((\d+),(\d+)\)", ctid).groups())
        if block >= 256 or (block << 15) + item - 1 != offset:
            raise ValueError(f"Unexpected CTID {ctid} at offset {offset}")
        if hidden(offset, len(lines), delete_mode):
            continue
        fields = [offset]
        for value in values[:2 if wide else 1]:
            fields.append(int(value == r"\N"))
            if value != r"\N":
                fields.append(int(value))
        for value in fields:
            digest = ((digest ^ value) * 1099511628211) & MASK
        count += 1
    return count, f"{digest:016x}"


def expected(path, wide, delete_mode):
    return expected_lines(Path(path).read_text().splitlines(), wide, delete_mode)


def synthetic_mixed():
    lines = []
    for i in range(1, 12001):
        user_id = r"\N" if i * 13 % 97 < 29 else str(i * 900000001 + 7)
        lines.append(f"(0,{i})\t{i % 31}\t{user_id}\t1")
    return lines


if __name__ == "__main__":
    hits, mixed = sys.argv[1:]
    for name, path, wide, delete_mode in (
        ("hits-narrow", hits, False, 0),
        ("hits-wide", hits, True, 0),
        ("mixed-wide", mixed, True, 0),
        ("mixed-deletes", mixed, True, 1),
    ):
        print(name, *expected(path, wide, delete_mode))
    for name, delete_mode in (
        ("mixed-long-deletes", 2),
        ("mixed-all-deletes", 3),
    ):
        print(name, *expected_lines(synthetic_mixed(), True, delete_mode))
