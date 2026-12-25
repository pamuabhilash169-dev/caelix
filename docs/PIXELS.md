# pixels

GUIs for Termux and Linux. Add widgets from top to bottom, then call `pixels.show()`.

    use pixels
    name = pixels.input("Your name")
    out = pixels.text("")
    function greet()
      out.value = "Hello {name.value}"
    pixels.button("Greet", greet)
    pixels.show()

| widget | `.value` |
|---|---|
| `title(words)`, `text(words)` | the words |
| `button(label, function)` | |
| `input(label)`, `password(label)` | String |
| `number_box(label)`, `slider(label, low, high)` | number |
| `checkbox(label)` | true / false |
| `select(label, list)` | the chosen item |
| `canvas(width, height)` | draw with `rect circle line write clear` |
| `row([widgets])` | puts them side by side |

- Read or change `widget.value` at any time; the page follows.
- `widget.on = function` runs on Enter (boxes) or change (others). A canvas calls `function(x, y)` when tapped.
- `pixels.every(seconds, function)` for animation, `pixels.alert(words)`, `pixels.quit()`.

The page is served only to this device, under a random address. One program, one window; it is not a web server for others.

## The window

On a Linux desktop `show()` opens, in this order: a GTK window (needs `python3-gi` and `gir1.2-webkit2-4.1` or `-4.0`), a
Chromium / Chrome / Edge / Brave window without tabs or address bar, or else the default browser. Closing either of the
first two ends the program. `PIXELS_WINDOW=gtk|app|browser` forces one.

### Android (Termux)

For a window of its own: install the **Termux:GUI** app from the same place as Termux (F-Droid or GitHub), then
`pkg install python` and `pip install termuxgui`. The first time, Android asks to allow JavaScript: accept it.
Without these, `pixels` uses the browser. Problems are logged in `$TMPDIR/pixels-window.log`.
