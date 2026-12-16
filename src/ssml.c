/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ssml.h"
#include <ctype.h>
#include <libxml/parser.h>
#include <stdlib.h>
#include <string.h>

static int stop(S3Text *chunk) {
    return chunk->stop && chunk->stop(chunk->context);
}
static int lead(char ch) {
    return ((unsigned char)ch & 0xc0) != 0x80;
}
static size_t utf8_length(const char *s) {
    size_t n = 0;
    for (; *s; s++)
        n += lead(*s);
    return n;
}
/* Raw character index of each character of the text nodes, in document order,
 * for well-formed input without DTD: what libxml2 hands to walk(). Skips tags,
 * comments and processing instructions, unwraps CDATA, counts an entity or
 * reference as one character and CR LF / lone CR as one (XML line endings). */
static size_t *source_map(const char *data, size_t bytes, size_t *count) {
    size_t *map = malloc((bytes + 1) * sizeof(*map));
    if (!map)
        return NULL;
    size_t n = 0, raw = 0, i = 0;
#define ADVANCE(to) do { size_t to_ = (to); for (; i < to_ && i < bytes; i++) raw += lead(data[i]); } while (0)
    while (i < bytes) {
        const char *rest = data + i;
        size_t left = bytes - i;
        if (left >= 4 && !memcmp(rest, "<!--", 4)) {
            const char *end = strstr(rest + 4, "-->");
            ADVANCE(end ? (size_t)(end - data) + 3 : bytes);
        } else if (left >= 9 && !memcmp(rest, "<![CDATA[", 9)) {
            ADVANCE(i + 9);
            const char *end = strstr(data + i, "]]>");
            size_t stop_at = end ? (size_t)(end - data) : bytes;
            while (i < stop_at) {
                if (lead(data[i]))
                    map[n++] = raw;
                if (data[i] == '\r' && i + 1 < stop_at && data[i + 1] == '\n')
                    ADVANCE(i + 1);
                ADVANCE(i + 1);
            }
            ADVANCE(end ? stop_at + 3 : bytes);
        } else if (left >= 2 && !memcmp(rest, "<?", 2)) {
            /* A processing instruction ends at the first ?>: quotes inside
             * are not attribute values. */
            const char *end = strstr(rest + 2, "?>");
            ADVANCE(end ? (size_t)(end - data) + 2 : bytes);
        } else if (*rest == '<') {
            char quote = 0;
            size_t j = i + 1;
            for (; j < bytes && (quote || data[j] != '>'); j++)
                if (quote ? data[j] == quote : data[j] == '"' || data[j] == '\'')
                    quote = quote ? 0 : data[j];
            ADVANCE(j < bytes ? j + 1 : bytes);
        } else if (*rest == '&') {
            map[n++] = raw;
            const char *end = memchr(rest, ';', left);
            ADVANCE(end ? (size_t)(end - data) + 1 : i + 1);
        } else {
            if (lead(*rest))
                map[n++] = raw;
            if (*rest == '\r' && left > 1 && rest[1] == '\n')
                ADVANCE(i + 1);
            ADVANCE(i + 1);
        }
    }
#undef ADVANCE
    *count = n;
    return map;
}
/* Characters of skipped text nodes below node (e.g. content of <mark>). */
static size_t skipped_length(xmlNode *node) {
    size_t n = 0;
    for (; node; node = node->next)
        if (node->type == XML_TEXT_NODE || node->type == XML_CDATA_SECTION_NODE)
            n += utf8_length((char *)node->content);
        else if (node->type == XML_ELEMENT_NODE)
            n += skipped_length(node->children);
    return n;
}
static int walk(xmlNode *node, S3Text *chunk) {
    for (; node; node = node->next) {
        if (stop(chunk))
            return 1;
        int status = 0;
        if (node->type == XML_TEXT_NODE || node->type == XML_CDATA_SECTION_NODE)
            status = s3_text_append(chunk, (char *)node->content);
        else if (node->type == XML_ELEMENT_NODE) {
            if (!xmlStrcmp(node->name, BAD_CAST "mark")) {
                xmlChar *name = xmlGetProp(node, BAD_CAST "name");
                if (name && *name && !strpbrk((char *)name, "\r\n"))
                    status = s3_text_mark(chunk, (char *)name);
                xmlFree(name);
                chunk->source_next += skipped_length(node->children);
            } else
                status = walk(node->children, chunk);
        }
        if (status)
            return status;
    }
    return 0;
}
/* Malformed SSML: strip tags; retain ordinary text. */
static int strip(S3Text *chunk, const char *data, size_t bytes) {
    char *plain = malloc(bytes + 1);
    size_t *raw_of = malloc((bytes + 1) * sizeof(*raw_of));
    if (!plain || !raw_of) {
        free(plain);
        free(raw_of);
        return -1;
    }
    size_t n = 0, raw = 0;
    size_t tag_start = bytes;
    char quote = 0;
    for (size_t i = 0; i < bytes; i++) {
        if (!(i & 4095) && stop(chunk)) {
            free(plain);
            free(raw_of);
            return 1;
        }
        char ch = data[i];
        if (i && lead(ch))
            raw++; /* raw = character index of data[i] */
        if (ch == '<') {
            size_t name = i + 1;
            if (name < bytes && data[name] == '/')
                name++;
            tag_start = name < bytes && (isalpha((unsigned char)data[name]) ||
                        data[name] == '_' || data[name] == ':' ||
                        data[name] == '!' || data[name] == '?') ? n : bytes;
            quote = 0;
        } else if (tag_start != bytes) {
            if (quote) {
                if (ch == quote)
                    quote = 0;
            } else if (ch == '"' || ch == '\'')
                quote = ch;
            else if (ch == '>') {
                n = tag_start;
                tag_start = bytes;
                continue;
            }
        }
        raw_of[n] = raw;
        plain[n++] = ch;
    }
    plain[n] = 0;
    /* Per-character map of the kept text back to raw characters. */
    size_t chars = 0;
    for (size_t i = 0; i < n; i++)
        if (lead(plain[i]))
            raw_of[chars++] = raw_of[i];
    chunk->source_next = 0;
    chunk->source_map = raw_of;
    chunk->source_map_len = chars;
    int status = s3_text_append(chunk, plain);
    chunk->source_map = NULL;
    free(plain);
    free(raw_of);
    return status;
}
int s3_ssml_feed(S3Text *chunk, const char *data, size_t bytes) {
    /* Build the XML tree incrementally so long messages can be cancelled
     * during parsing, before producing any audio or marks. */
    xmlParserCtxt *parser = xmlCreatePushParserCtxt(NULL, NULL, NULL, 0, NULL);
    xmlDoc *doc = NULL;
    int error = !parser, cancelled = 0;
    if (parser) {
        xmlCtxtUseOptions(parser, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
        error = xmlParseChunk(parser, "<root>", 6, 0);
        for (size_t i = 0; i < bytes && !error && !(cancelled = stop(chunk)); i += 4096) {
            size_t n = bytes - i < 4096 ? bytes - i : 4096;
            error = xmlParseChunk(parser, data + i, (int)n, 0);
        }
        if (!error && !cancelled && !(cancelled = stop(chunk)))
            error = xmlParseChunk(parser, "</root>", 7, 1);
        doc = parser->myDoc;
        parser->myDoc = NULL;
        xmlFreeParserCtxt(parser);
    }
    int status;
    if (cancelled)
        status = 1;
    else if (!error && doc && !doc->intSubset && !doc->extSubset) {
        size_t count = 0;
        size_t *map = source_map(data, bytes, &count);
        chunk->source_next = 0;
        chunk->source_map = map;
        chunk->source_map_len = map ? count : 0;
        status = map ? walk(xmlDocGetRootElement(doc)->children, chunk) : -1;
        chunk->source_map = NULL;
        free(map);
    }
    else
        status = strip(chunk, data, bytes);
    xmlFreeDoc(doc);
    return status;
}
