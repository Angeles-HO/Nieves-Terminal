import re


def clock(seconds):
    seconds = max(0, int(seconds or 0))
    if seconds >= 3600:
        return f'{seconds // 3600}:{seconds // 60 % 60:02d}:{seconds % 60:02d}'
    return f'{seconds // 60:02d}:{seconds % 60:02d}'


def classic_bar(width, position, duration, volume, paused, muted=False, nerd=False,
                show_previous=False, has_previous=False, has_next=False):
    padding = min(5, max(0, (width - 31) // 2))
    width -= 2 * padding
    small_digits = str.maketrans('0123456789', '⁰¹²³⁴⁵⁶⁷⁸⁹')
    icons = ({'play':'\uf04b', 'pause':'\uf04c', 'previous':'\uf048', 'next':'\uf051',
              'back5':'\uf04a5', 'forward5':'5\uf04e', 'back10':'\uf04a10', 'forward10':'10\uf04e',
              'volume':'\uf028', 'mute':'\uf026'} if nerd else
             {'play':'▶', 'pause':'❚❚', 'previous':'|◀', 'next':'▶|',
              'back5':'‹5', 'forward5':'5›', 'back10':'«10', 'forward10':'10»',
              'volume':'vol', 'mute':'mudo'})
    icons = {name: icon.translate(small_digits) for name, icon in icons.items()}
    buttons = [('back10', icons['back10']), ('back5', icons['back5']),
               ('pause', icons['play' if paused else 'pause']), ('forward5', icons['forward5']),
               ('forward10', icons['forward10']), ('next', icons['next'])]
    if show_previous: buttons.insert(0, ('previous', icons['previous']))
    elapsed, total = clock(position).translate(small_digits), clock(duration).translate(small_digits)
    volume_text = f'{icons["mute" if muted else "volume"]} {round(volume)} %'.translate(small_digits)
    def minimum():
        return sum(len(text) for _, text in buttons) + 2 * (len(buttons) - 1) + (2 + len(volume_text) if volume_text else 0)
    for remove in (('back10', 'forward10'), ('back5', 'forward5'), ('previous',), ('next',)):
        if minimum() <= width: break
        buttons = [(name, text) for name, text in buttons if name not in remove]
    if minimum() > width: volume_text = ''
    bar_size = max(0, width - len(elapsed) - len(total) - 2)
    progress = min(bar_size - 1, max(0, int(position / duration * (bar_size - 1)))) if duration and bar_size else 0
    bar = '━' * progress + '●' + '─' * (bar_size - progress - 1) if bar_size else ''
    timeline = (elapsed + ' ' + bar + ' ' + total)[:width]
    spans = {'seek': (len(elapsed) + 1, len(elapsed) + 1 + bar_size)}
    button_width = sum(len(value) for _, value in buttons) + 2 * (len(buttons) - 1)
    right_limit = width - button_width - (len(volume_text) + 2 if volume_text else 0)
    controls = ' ' * max(0, min((width - button_width) // 2, right_limit))
    for index, (name, value) in enumerate(buttons):
        if index: controls += '  '
        spans[name] = (len(controls), len(controls) + len(value))
        controls += value
    if volume_text:
        controls += ' ' * max(1, width - len(controls) - len(volume_text))
        spans['mute'] = (len(controls), len(controls) + len(volume_text))
        controls += volume_text
    disabled = {name for name, available in (('previous', has_previous), ('next', has_next)) if not available}
    spans = {name: (start + padding, end + padding) for name, (start, end) in spans.items()}
    return ' ' * padding + timeline + ' ' * padding + '\n' + ' ' * padding + controls + ' ' * padding, spans, disabled


def matching_neighbors(paths, index, media_type, probe, canceled=lambda: False):
    result = []
    for direction in (-1, 1):
        found = None
        candidate = index + direction
        while 0 <= candidate < len(paths) and not canceled():
            if probe(paths[candidate]) == media_type:
                found = candidate
                break
            candidate += direction
        result.append(found)
    return tuple(result)


class InputDecoder:
    sequences = {
        b'\x1b[D': 'left', b'\x1b[C': 'right', b'\x1b[A': 'up', b'\x1b[B': 'down',
        b'\x1b[1;2D': 'shift-left', b'\x1b[1;2C': 'shift-right',
        b'\x1bOD': 'left', b'\x1bOC': 'right', b'\x1bOA': 'up', b'\x1bOB': 'down',
    }

    def __init__(self):
        self.pending = b''

    def feed(self, data, flush_escape=False):
        self.pending += data
        events = []
        while self.pending:
            if self.pending[0] != 27:
                events.append(chr(self.pending[0]))
                self.pending = self.pending[1:]
                continue
            mouse = re.match(rb'\x1b\[<(\d+);(\d+);(\d+)([Mm])', self.pending)
            if mouse:
                button = int(mouse.group(1))
                if mouse.group(4) == b'M' and button in (0, 32, 64, 65):
                    kind = {0:'click', 32:'drag', 64:'wheel-up', 65:'wheel-down'}[button]
                    events.append((kind, int(mouse.group(2)), int(mouse.group(3))))
                elif mouse.group(4) == b'm' and button == 0:
                    events.append(('release', int(mouse.group(2)), int(mouse.group(3))))
                self.pending = self.pending[mouse.end():]
                continue
            cursor = re.match(rb'\x1b\[(\d+);(\d+)R', self.pending)
            if cursor:
                events.append(('cursor', int(cursor.group(2)), int(cursor.group(1))))
                self.pending = self.pending[cursor.end():]
                continue
            matched = next((sequence for sequence in self.sequences if self.pending.startswith(sequence)), None)
            if matched:
                events.append(self.sequences[matched])
                self.pending = self.pending[len(matched):]
                continue
            if not flush_escape and (self.pending == b'\x1b' or
                    any(sequence.startswith(self.pending) for sequence in self.sequences) or
                    re.fullmatch(rb'\x1b\[\d+(?:;\d*)?', self.pending) or
                    self.pending.startswith(b'\x1b[<')):
                break
            events.append('escape')
            self.pending = self.pending[1:]
        return events