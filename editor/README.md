# Editor support for .clx files

## nano (Termux default)
    mkdir -p ~/.nano
    cp editor/nano/caelix.nanorc ~/.nano/
    echo 'include "~/.nano/caelix.nanorc"' >> ~/.nanorc
Open any `.clx` file with `nano file.clx`. Known nano limit: a `//` inside a string (like a URL) colors the rest of the line as a comment.

## vim
    mkdir -p ~/.vim/syntax ~/.vim/ftdetect
    cp editor/vim/syntax/caelix.vim ~/.vim/syntax/
    cp editor/vim/ftdetect/caelix.vim ~/.vim/ftdetect/

## VS Code
Copy `editor/vscode-caelix` into `~/.vscode/extensions/` (or package it with `vsce package`) and reload the window.

## Without an editor
    caelix --highlight file.clx            print the file in color
    caelix --highlight file.clx | less -R  page it
Set `NO_COLOR=1` to turn colors off (the REPL honors it too).
