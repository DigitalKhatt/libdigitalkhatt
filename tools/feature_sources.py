"""Read local VMF feature modules for tools that work on source text."""

from pathlib import Path
import re


_INCLUDE = re.compile(r'^[ \t]*include\s*\(\s*([^()\s]+)\s*\)\s*;', re.MULTILINE)


def feature_sources(entry, *, keep=()):
    """Return the entry and its includes in discovery order, relative to the entry."""
    files = {}

    def visit(name):
        if name in files or name in keep:
            return
        if Path(name).is_absolute() or '..' in Path(name).parts:
            raise ValueError(f'Expected a project-relative feature path, got {name}')
        source = files[name] = (entry.parent / name).read_text(encoding='utf-8-sig')
        for child in _INCLUDE.findall(source):
            visit(child)

    visit(entry.name)
    return files


def expanded_features(entry, *, keep=()):
    """Build one self-contained source, leaving requested generated includes in place."""
    files = feature_sources(entry, keep=keep)

    def expand(name, parents):
        if name in parents:
            raise ValueError(f'Cyclic feature include at {name}')
        return _INCLUDE.sub(lambda m: m[0] if m[1] in keep else expand(m[1], parents + (name,)),
                            files[name])

    return expand(entry.name, ())
