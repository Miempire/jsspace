"""Fallback syntax check only, NOT a replacement for flutter analyze/test.
Install: python -m pip install --target .validation/packages tree-sitter-dart
Run from flutter_app: python test/validate_dart_syntax.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path('.validation/packages')))
from tree_sitter import Language, Parser
import tree_sitter_dart

parser = Parser(Language(tree_sitter_dart.language()))
failed = False
files = sorted([*Path('lib').glob('*.dart'), *Path('test').glob('*.dart')])
for path in files:
    tree = parser.parse(path.read_bytes())
    errors = []

    def visit(node):
        if node.type == 'ERROR' or node.is_missing:
            errors.append((node.type, node.start_point, node.end_point))
        for child in node.children:
            visit(child)

    visit(tree.root_node)
    print(f"{'FAIL' if errors else 'PASS'} {path}", errors if errors else '')
    failed |= bool(errors)
print(f'{len(files)} Dart files parsed; syntax errors: {failed}')
sys.exit(int(failed))
