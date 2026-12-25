"""Shared font source identity for native layout and static web assets."""
import hashlib
import json
from pathlib import Path

if __package__:
    from .feature_sources import feature_sources
else:
    from feature_sources import feature_sources

MACROS = ('mfplain.mp', 'mpost.mp', 'vmf.mp')


def project_sources(project):
    metadata = project.with_name('font-project.json')
    sources = [project.name, 'features.fea', 'parameters.json']
    if project.with_name('mark-offsets.json').is_file():
        sources.append('mark-offsets.json')
    config = {}
    if metadata.is_file():
        sources.append(metadata.name)
        config = json.loads(metadata.read_text(encoding='utf-8-sig'))
    sources.extend(config.get('featureFiles', []))
    for name in feature_sources(project.with_name('features.fea')):
        if name not in sources:
            sources.append(name)
    sources.extend(config.get('glyphFiles', ['glyphs.mp']))
    for name in sources:
        if Path(name).is_absolute() or '..' in Path(name).parts:
            raise ValueError(f'Invalid project-relative font asset {name}')
    return sources


def font_fingerprint(project, macros, plugin_dir=None):
    """Hash names and content, independent of checkout path and native/wasm binaries."""
    files = {'macros/'+name: macros/name for name in MACROS}
    files.update({'font/'+name: project.parent/name for name in project_sources(project)})
    for path in (plugin_dir or project.parent).iterdir():
        if path.suffix in ('.cpp', '.h', '.hpp', '.inc'):
            files['plugin/'+path.name] = path
    digest = hashlib.sha256()
    for name, path in sorted(files.items()):
        digest.update(name.encode('utf-8') + b'\0')
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()
