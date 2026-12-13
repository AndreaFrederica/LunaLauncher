"""Print a Classic World Tools command, or record a launch without modifying the world."""
import json
from pathlib import Path
import sys
from uuid import uuid4


def quote(path):
    return '"' + path.as_posix().replace('\\', '\\\\').replace('"', '\\"') + '"'


def check(args, cwd):
    return {
        'argc': len(args),
        'world_matches_cwd': bool(args) and args[0] == str(cwd),
        'embedded_world_matches': args[1:2] == ['--world=' + str(cwd)],
        'literal_arguments': args[2:] == ['two words', '&', 'literal'],
    }


if __name__ == '__main__':
    script = Path(__file__).resolve()
    if len(sys.argv) == 1:
        print(quote(Path(sys.executable)), '-I -B', quote(script),
              '${WORLD_PATH} --world=${WORLD_PATH} "two words" & literal')
    else:
        result = check(sys.argv[1:], Path.cwd())
        result['pass'] = result['argc'] == 5 and all(result.values())
        result['run'] = str(uuid4())
        script.with_name('l12-probe-result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        sys.exit(0 if result['pass'] else 1)
