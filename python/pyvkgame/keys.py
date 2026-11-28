"""Key codes for Window.is_key_down() (GLFW values). Full input handling arrives in M4."""

SPACE = 32
APOSTROPHE = 39
COMMA = 44
MINUS = 45
PERIOD = 46
SLASH = 47
ESCAPE = 256
ENTER = 257
TAB = 258
BACKSPACE = 259
INSERT = 260
DELETE = 261
RIGHT = 262
LEFT = 263
DOWN = 264
UP = 265
PAGE_UP = 266
PAGE_DOWN = 267
HOME = 268
END = 269
LEFT_SHIFT = 340
LEFT_CONTROL = 341
LEFT_ALT = 342
RIGHT_SHIFT = 344
RIGHT_CONTROL = 345
RIGHT_ALT = 346

# Letters A..Z and digits 0..9, e.g. keys.A, keys.NUM_0
for _code in range(ord("A"), ord("Z") + 1):
    globals()[chr(_code)] = _code
for _digit in range(10):
    globals()[f"NUM_{_digit}"] = 48 + _digit
# Function keys F1..F25
for _n in range(1, 26):
    globals()[f"F{_n}"] = 289 + _n
del _code, _digit, _n
