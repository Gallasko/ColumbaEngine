An SVG figure for the ColumbaEngine blog was just drawn, before the author sees it. Check it on
its picture, the way the site shows it, and fix it when something is wrong.

What it should show (the author's marker in the chapter):

    {{marker}}

{{asked}}

Its SVG:

<<<
{{svg}}
>>>

How it looks on the site: {{png}} (Read it: judge the picture, not only the source).

Look for: text cut off, overlapping or hidden under a shape; shapes filled solid that should be
outlined; boxes or arrows with no visible stroke; arrows that point at the wrong thing or miss it;
parts outside the viewBox or crowded into a corner; anything the marker asks for that is missing.

If the picture is right, `problems` and `svg` are empty. Otherwise `problems` says in a few plain
words what was wrong, and `svg` is the whole fixed SVG (fix only what is wrong, keep the rest).

{{svgRules}}
