// The font catalogue: every face fontconfig lists, each reachable by a private fontconfig
// family alias so Pango picks exactly that file. Ported from GIMP's font factory
// (app/text/gimpfontfactory.c, gimpfont.c; Copyright (C) 2003 Michael Natterer and Sven
// Neumann, GPL-3 or later), with this project's stable aliases and missing-face identities.
#pragma once
#include <string>
#include <vector>

namespace oma::core::textlayer {

struct Font {
    std::string name;      // what the interface lists: "Family Style", unique ("… #2")
    std::string lookup;    // the Pango family that selects this face: "omafont<sha256>", or a generic family
    std::string family, style, fullname, psname, file;
    int index = 0, weight = -1, slant = -1, width = -1, version = -1;
    bool internal = false; // a generic alias (Sans-serif, Serif, Monospace)
    bool missing = false;  // a face a document asked for that is not installed
};

// Loads the catalogue on first use. Fontconfig's current configuration gains the aliases.
const std::vector<Font> &fonts();
// Reads the installed faces again. Missing identities are kept; a face that has appeared is
// listed again under its alias.
void refreshFonts();
// The standard face for new text: Sans-serif.
const Font &standardFont();
// By listed name, then alias, then missing identity. Null when unknown.
const Font *findFont(const std::string &nameOrLookup);
// A face by PostScript name, as a PSD names it: an installed face, else a generic alias that
// resolves to it, else a missing identity that keeps the name ("omamissing<sha256>").
const Font &fontForPostScript(const std::string &psname);
// A missing identity for these fields (stable: the same fields give the same lookup name).
const Font &missingFont(const std::string &fullname, const std::string &family, const std::string &style,
                        const std::string &psname);
// The face a Pango font description names (its family is a lookup name or a family).
const Font *fontForDescription(const std::string &description);

}  // namespace oma::core::textlayer
