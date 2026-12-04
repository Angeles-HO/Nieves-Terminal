import argparse
import json
import resource
import signal
import sys

soft_limit, hard_limit = resource.getrlimit(resource.RLIMIT_AS)
limit = min(value for value in (2 * 1024**3, soft_limit, hard_limit) if value != resource.RLIM_INFINITY)
resource.setrlimit(resource.RLIMIT_AS, (limit, hard_limit))
signal.signal(signal.SIGALRM, signal.SIG_DFL)
signal.alarm(10)

from discover import MediaError, discover


def main():
    parser = argparse.ArgumentParser(prog='iav -i')
    parser.add_argument('file')
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    try:
        info = discover(args.file)
    except (MediaError, OSError, ValueError) as error:
        print('iav: ' + str(error), file=sys.stderr)
        return 1
    finally:
        signal.alarm(0)
    if args.json:
        print(json.dumps(info, ensure_ascii=False))
    else:
        print('Archivo:', info['path'])
        print('Duración:', info['duration'] if info['duration'] is not None else 'desconocida')
        print('Contenedor:', info['container'] or 'desconocido')
        for stream in info['audio']:
            print('Audio:', stream['codec'], '|', stream['channels'], 'canales |', stream['sample_rate'], 'Hz |', stream['bitrate'], 'bit/s')
        for stream in info['video']:
            print('Video:', stream['codec'], '|', str(stream['width']) + 'x' + str(stream['height']),
                  '|', str(stream['fps']['numerator']) + '/' + str(stream['fps']['denominator']), 'fps |', stream['bitrate'], 'bit/s')
        for name, value in info['tags'].items():
            print(name.capitalize() + ':', value)
    return 0


if __name__ == '__main__':
    sys.exit(main())