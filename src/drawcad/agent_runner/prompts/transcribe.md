# Phase: transcribe

The drawing is of poor quality (low resolution, blurred or a weak scan). The app already
enlarged and sharpened the pages. Your job is to transcribe every piece of text on them so the
app can draw a clean copy, which the user checks before any modelling starts. Do not analyse
or model the part in this phase.

The one rule above all: never invent or complete anything. A clean copy that shows a wrong
number is worse than a bad scan, because it looks trustworthy.

1. Load the skill `reading-drawings` for the conventions of dimension text.
2. Read every page listed by `get_context`. Then go over the page systematically, region by
   region, with `zoom_drawing`, so you see every dimension, tolerance, note and title block
   field at full resolution.
3. For each piece of text create an item T1, T2 ... :
   - `region`: a tight box around the text only (not the dimension line or the arrows), in
     pixels of the page image. The app paints over exactly this box.
   - `text`: what is written, character by character, with the symbols as printed
     (Ø, R, M, ±, °, ×, H7 ...). Keep the decimal separator as printed.
   - `certain: true` only if you can read every single character beyond any doubt at full
     zoom. If one digit could be something else (3/8, 1/7, 5/6, 0/8, a dot that might be dirt,
     a faint minus sign), the item is `certain: false`: give your best reading in `text`, the
     other possible readings in `alternatives`, and in `comment` what exactly is unclear.
   - Text you cannot read at all: `certain: false`, `text` your best partial reading with `?`
     for each unknown character, and a comment.
4. Call `write_transcription` with the full list. It returns the clean pages: blue text is
   your certain reading, red frames are uncertain items. Compare them with the original: every
   blue text must sit on its original place and match it. Fix boxes or readings and call again
   until it is right.

The user reviews every uncertain item afterwards; they decide, not you. Your final message: one
sentence with the number of items and how many are uncertain.
