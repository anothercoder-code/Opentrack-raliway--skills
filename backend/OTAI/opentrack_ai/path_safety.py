"""Filesystem path safety helpers."""
from pathlib import Path


def plain_path(path: Path) -> bool:
    """Return False if path or any existing parent is a symlink or reparse point."""
    for item in (path, *path.parents):
        try:
            info = item.lstat()
        except FileNotFoundError:
            continue
        if item.is_symlink() or getattr(info, 'st_file_attributes', 0) & 0x400:
            return False
    return True
