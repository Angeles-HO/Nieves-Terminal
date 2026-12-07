import argparse
import math
import os


def timestamp(value):
    parts = value.split(':')
    if not 1 <= len(parts) <= 3 or any(not part.isdecimal() for part in parts):
        raise argparse.ArgumentTypeError('tiempo no válido')
    numbers = [int(part) for part in parts]
    if any(number >= 60 for number in numbers[1:]):
        raise argparse.ArgumentTypeError('minutos y segundos deben ser menores de 60')
    return sum(number * 60 ** index for index, number in enumerate(reversed(numbers)))


def positive_integer(value):
    try:
        number = int(value)
    except ValueError as error:
        raise argparse.ArgumentTypeError('se requiere un entero positivo') from error
    if number < 1:
        raise argparse.ArgumentTypeError('se requiere un entero positivo')
    return number


def volume(value):
    try:
        number = float(value)
    except ValueError as error:
        raise argparse.ArgumentTypeError('el volumen debe estar entre 0 y 100') from error
    if not math.isfinite(number) or not 0 <= number <= 100:
        raise argparse.ArgumentTypeError('el volumen debe estar entre 0 y 100')
    return number


def parser():
    result = argparse.ArgumentParser(prog='iav', allow_abbrev=False,
                                     description='Inspeccionar o reproducir audio y video')
    result.add_argument('-i', '--info', action='store_true')
    result.add_argument('-w', '--width', type=positive_integer)
    result.add_argument('-H', '--height', type=positive_integer)
    result.add_argument('--start', type=timestamp)
    result.add_argument('--volume', type=volume)
    result.add_argument('--mute', action='store_true')
    result.add_argument('--loop', action='store_true')
    result.add_argument('--no-video', action='store_true')
    result.add_argument('--json', action='store_true')
    result.add_argument('file')
    return result


def parse_args(arguments):
    argument_parser = parser()
    options = argument_parser.parse_args(arguments)
    options.file = os.path.expanduser(options.file)
    if options.json and not options.info:
        argument_parser.error('--json requiere -i')
    if options.info and (options.width is not None or options.height is not None or options.start is not None or
                         options.volume is not None or options.mute or options.loop or options.no_video):
        argument_parser.error('-i no admite opciones de reproducción')
    if options.start is None: options.start = 0
    if options.volume is None: options.volume = 100
    return options
