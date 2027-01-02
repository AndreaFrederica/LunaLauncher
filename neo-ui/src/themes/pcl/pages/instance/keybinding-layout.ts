export interface BindingKey {
  label: string;
  modern: string;
  legacy: number;
  width: number;
}

function keyboardRow(row: string): BindingKey[] {
  return row.split(' ').map(entry => {
    const [label, name, code, width = '1'] = entry.split('|');
    return { label, modern: 'key.keyboard.' + name, legacy: Number(code), width: Number(width) };
  });
}

export const keyboard = [
  [
    keyboardRow('Esc|escape|1 F1|f1|59 F2|f2|60 F3|f3|61 F4|f4|62 F5|f5|63 F6|f6|64 F7|f7|65 F8|f8|66 F9|f9|67 F10|f10|68 F11|f11|87 F12|f12|88'),
    keyboardRow('`|grave.accent|41 1|1|2 2|2|3 3|3|4 4|4|5 5|5|6 6|6|7 7|7|8 8|8|9 9|9|10 0|0|11 -|minus|12 =|equal|13 Backspace|backspace|14|2'),
    keyboardRow('Tab|tab|15|1.5 Q|q|16 W|w|17 E|e|18 R|r|19 T|t|20 Y|y|21 U|u|22 I|i|23 O|o|24 P|p|25 [|left.bracket|26 ]|right.bracket|27 \\|backslash|43|1.5'),
    keyboardRow('Caps|caps.lock|58|1.75 A|a|30 S|s|31 D|d|32 F|f|33 G|g|34 H|h|35 J|j|36 K|k|37 L|l|38 ;|semicolon|39 \'|apostrophe|40 Enter|enter|28|2.25'),
    keyboardRow('Shift|left.shift|42|2.25 Z|z|44 X|x|45 C|c|46 V|v|47 B|b|48 N|n|49 M|m|50 ,|comma|51 .|period|52 /|slash|53 Shift|right.shift|54|2.75'),
    keyboardRow('Ctrl|left.control|29|1.25 Win|left.win|219|1.25 Alt|left.alt|56|1.25 Space|space|57|6.25 Alt|right.alt|184|1.25 Win|right.win|220|1.25 Menu|menu|221|1.25 Ctrl|right.control|157|1.25'),
  ],
  [
    keyboardRow('PrtSc|print.screen|183 ScrLk|scroll.lock|70 Pause|pause|197'),
    keyboardRow('Ins|insert|210 Home|home|199 PgUp|page.up|201'),
    keyboardRow('Del|delete|211 End|end|207 PgDn|page.down|209'),
    [],
    keyboardRow('↑|up|200'),
    keyboardRow('←|left|203 ↓|down|208 →|right|205'),
  ],
  [
    [],
    keyboardRow('Num|num.lock|69 /|keypad.divide|181 *|keypad.multiply|55 -|keypad.subtract|74'),
    keyboardRow('7|keypad.7|71 8|keypad.8|72 9|keypad.9|73 +|keypad.add|78'),
    keyboardRow('4|keypad.4|75 5|keypad.5|76 6|keypad.6|77'),
    keyboardRow('1|keypad.1|79 2|keypad.2|80 3|keypad.3|81 Enter|keypad.enter|156'),
    keyboardRow('0|keypad.0|82|2 .|keypad.decimal|83'),
  ],
];

export const mouse = ['left', 'right', 'middle', '4', '5', '6', '7', '8'].map((name, index) => ({
  label: name,
  modern: 'key.mouse.' + name,
  legacy: -100 + index,
  width: 1,
}));

const keys = [...keyboard.flat(2), ...mouse];
export const unbound = { modern: 'key.keyboard.unknown', legacy: 0 };

export function bindingKey(value: string): BindingKey | undefined {
  const primary = value.split(':', 1)[0];
  return keys.find(key => key.modern === primary || String(key.legacy) === primary);
}

export function bindingWithKey(value: string, key: Pick<BindingKey, 'modern' | 'legacy'>): string {
  const separator = value.indexOf(':');
  const primary = separator < 0 ? value : value.slice(0, separator);
  const suffix = separator < 0 ? '' : value.slice(separator);
  const isModifier = /(?:control|shift|alt|win|menu)/.test(key.modern);
  if (isModifier) {
    const modifier = key.modern.includes('shift') ? 'SHIFT'
      : key.modern.includes('alt') ? 'ALT'
      : key.modern.includes('win') ? 'WIN'
      : key.modern.includes('menu') ? 'MENU' : 'CONTROL';
    const code = String(key.legacy);
    const existingPrimary = primary === unbound.modern || primary === String(unbound.legacy) ? key.modern : primary;
    return existingPrimary + ':' + modifier + ':' + code;
  }
  return (/^-?\d+$/.test(primary) ? String(key.legacy) : key.modern) + suffix;
}
