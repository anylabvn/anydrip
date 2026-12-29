"""Check component include direction and public header conventions."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
DEPENDENCIES = {
    'core': set(),
    'network': {'core'},
    'storage': {'core'},
    'gateway': {'core', 'network'},
    'integrations': {'core', 'network'},
    'proxy': {'core', 'network', 'storage', 'integrations'},
    'control': {'core', 'network', 'storage', 'integrations', 'proxy', 'gateway'},
}


def check():
    errors = []
    for name, dependencies in DEPENDENCIES.items():
        component = ROOT / 'components' / name
        for source in [*component.rglob('*.cpp'), *component.rglob('*.hpp')]:
            text = source.read_text(encoding='utf8')
            for header in re.findall(r'#include\s+"([^"]+)"', text):
                if header.endswith('.cpp'):
                    errors.append(f'{source}: included implementation {header}')
                if header.startswith('anydrip/'):
                    target = header.split('/')[1]
                    if target not in dependencies | {name}:
                        errors.append(f'{source}: forbidden dependency on {target}')
                    if not (ROOT / 'components' / target / 'include' / header).is_file():
                        errors.append(f'{source}: missing header {header}')
            if source.suffix == '.hpp' and 'using namespace std' in text:
                errors.append(f'{source}: namespace import in public header')
        if not (component / 'CMakeLists.txt').is_file():
            errors.append(f'{component}: missing component target')
    transparent = [
        ROOT / 'components' / 'gateway' / 'src' / 'output',
        ROOT / 'components' / 'gateway' / 'src' / 'exchange.cpp',
        ROOT / 'components' / 'control' / 'src' / 'bridge.cpp',
        ROOT / 'components' / 'network' / 'src' / 'tunnel',
    ]
    for path in transparent:
        sources = [path] if path.is_file() else [*path.rglob('*.cpp'), *path.rglob('*.hpp')]
        for source in sources:
            if re.search(r'opencode', source.read_text(encoding='utf8'), re.IGNORECASE):
                errors.append(f'{source}: relay path must stay transparent (opencode reference)')
    if errors:
        raise SystemExit('\n'.join(errors))
    print(f'{len(DEPENDENCIES)} component boundaries passed')


if __name__ == '__main__':
    check()
