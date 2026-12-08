# Project Aurora

Aurora is a *small*, **fast** and ~~complicated~~ simple toolkit for rendering
documents. It follows [CommonMark](https://commonmark.org) and the GitHub
extensions, with `inline code`, ***strong emphasis*** and autolinks such as
https://example.com/docs.

> **Note**
> Everything in this file is sample content used to check the layout of the
> viewer: headings, lists, tables, code, quotes and images.

## Getting started

1. Download the latest release.
2. Copy `aurora.exe` anywhere you like.
3. Run it once to register the file types:
   ```powershell
   .\aurora.exe /register
   ```
4. Open a document with a double-click.

### Features

- Paragraphs, headings and emphasis
- Nested lists
  - Ordered and unordered
  - Task lists
    - [x] Parser
    - [x] Layout engine
    - [ ] Printing
- Tables with alignment
- Syntax highlighting for common languages

## Configuration

| Option      | Type    | Default | Description                              |
|:------------|:-------:|--------:|:-----------------------------------------|
| `theme`     | string  | `auto`  | Color theme: `light`, `dark` or `auto`   |
| `zoom`      | number  | 100     | Initial zoom level in percent            |
| `wrap`      | boolean | true    | Wrap long lines in code blocks           |
| `watch`     | boolean | true    | Reload the document when the file changes |

## Code

```c
// Returns the number of words in a string
int CountWords(const wchar_t* psz) {
   int c = 0;
   BOOL fInWord = FALSE;
   for (; *psz != 0; psz++) {
      if (iswspace(*psz)) {
         fInWord = FALSE;
      } else if (!fInWord) {
         fInWord = TRUE;
         c++;
      }
   }
   return(c);
}
```

```python
def fibonacci(n: int) -> list[int]:
    """Return the first n Fibonacci numbers."""
    a, b = 0, 1
    result = []
    for _ in range(n):
        result.append(a)
        a, b = b, a + b
    return result  # e.g. [0, 1, 1, 2, 3]
```

```json
{
  "name": "aurora",
  "version": "1.4.2",
  "private": true,
  "features": ["tables", "tasks", "highlight"]
}
```

## Images

![Render time chart](images/chart.png)

## Quotes

> Simplicity is prerequisite for reliability.
>
> > Nested quotes are indented once more and keep the muted color.

---

Footnote-style references work too: see the [specification][spec] and the
[guide](#getting-started) above.

[spec]: https://spec.commonmark.org/ "CommonMark Spec"
