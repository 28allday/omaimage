// File Information: the document's XMP packet, read and edited as XML. The five authored fields
// are Dublin Core properties (title, creator, description, subject, rights); every other property
// is listed as an Xmp.<prefix>.<name> tag. Editing the fields changes only those five properties;
// "remove other metadata" leaves a packet with just them.
#include <QDomDocument>
#include <QDomElement>
#include <QDomNamedNodeMap>
#include <QString>
#include <QStringList>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <stddef.h>
#include <stdint.h>
extern "C" {
#include "../api/bridge.h"
int oma_core_set_xmp(const char *xml, const char *name);
}

namespace {

const QString kRdf = QStringLiteral("http://www.w3.org/1999/02/22-rdf-syntax-ns#");
const QString kDc = QStringLiteral("http://purl.org/dc/elements/1.1/");
const char *const kFieldNames[5] = {"title", "creator", "description", "subject", "rights"};

QString packet() {
    char *xml = oma_doc_metadata_xml();
    const QString text = QString::fromUtf8(xml ? xml : "");
    std::free(xml);
    return text;
}

bool parse(const QString &xml, QDomDocument &dom) {
    if (xml.trimmed().isEmpty()) return false;
    return bool(dom.setContent(xml, QDomDocument::ParseOption::UseNamespaceProcessing));
}

// Every rdf:Description, in document order.
QList<QDomElement> descriptions(QDomDocument &dom) {
    QList<QDomElement> out;
    const QDomNodeList list = dom.elementsByTagNameNS(kRdf, QStringLiteral("Description"));
    for (int i = 0; i < list.size(); ++i) out << list.at(i).toElement();
    return out;
}

QStringList items(const QDomElement &property) {
    QStringList out;
    const QDomNodeList lis = property.elementsByTagNameNS(kRdf, QStringLiteral("li"));
    for (int i = 0; i < lis.size(); ++i) out << lis.at(i).toElement().text();
    return out;
}

// A property's value as text: an Alt's default, a list's items, a resource or plain text.
QString valueOf(const QDomElement &property, const QString &separator) {
    const QDomNodeList alt = property.elementsByTagNameNS(kRdf, QStringLiteral("Alt"));
    if (!alt.isEmpty()) {
        const QDomNodeList lis = alt.at(0).toElement().elementsByTagNameNS(kRdf, QStringLiteral("li"));
        for (int i = 0; i < lis.size(); ++i)
            if (lis.at(i).toElement().attribute(QStringLiteral("xml:lang")) == QStringLiteral("x-default")) return lis.at(i).toElement().text();
        return lis.isEmpty() ? QString() : lis.at(0).toElement().text();
    }
    if (!property.elementsByTagNameNS(kRdf, QStringLiteral("Seq")).isEmpty() || !property.elementsByTagNameNS(kRdf, QStringLiteral("Bag")).isEmpty())
        return items(property).join(separator);
    if (property.hasAttributeNS(kRdf, QStringLiteral("resource"))) return property.attributeNS(kRdf, QStringLiteral("resource"));
    return property.text();
}

// A Dublin Core field from any description, as an element or an attribute.
QString field(QDomDocument &dom, int index) {
    for (const QDomElement &description : descriptions(dom)) {
        const QString name = QString::fromLatin1(kFieldNames[index]);
        if (description.hasAttributeNS(kDc, name)) return description.attributeNS(kDc, name);
        const QDomNodeList found = description.elementsByTagNameNS(kDc, name);
        if (!found.isEmpty()) return valueOf(found.at(0).toElement(), QStringLiteral("\n"));
    }
    return {};
}

struct Tag {
    QString name, value;
};

// The packet's properties, one level down: attributes and child elements of each description.
std::vector<Tag> tags(QDomDocument &dom) {
    std::vector<Tag> out;
    for (const QDomElement &description : descriptions(dom)) {
        const QDomNamedNodeMap attributes = description.attributes();
        for (int i = 0; i < attributes.size(); ++i) {
            const QDomAttr a = attributes.item(i).toAttr();
            if (a.namespaceURI() == kRdf || a.prefix() == QStringLiteral("xmlns") || a.name().startsWith(QStringLiteral("xmlns")) || a.prefix().isEmpty()) continue;
            out.push_back({QStringLiteral("Xmp.") + a.prefix() + QLatin1Char('.') + a.localName(), a.value()});
        }
        for (QDomNode node = description.firstChild(); !node.isNull(); node = node.nextSibling()) {
            const QDomElement e = node.toElement();
            if (e.isNull() || e.prefix().isEmpty()) continue;
            out.push_back({QStringLiteral("Xmp.") + e.prefix() + QLatin1Char('.') + e.localName(), valueOf(e, QStringLiteral(", "))});
        }
    }
    return out;
}

QString emptyPacket() {
    return QStringLiteral("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"%1\"><rdf:Description rdf:about=\"\" xmlns:dc=\"%2\"/></rdf:RDF></x:xmpmeta>").arg(kRdf, kDc);
}

// Sets the five fields in dom: removed everywhere, then written to the first description.
void setFields(QDomDocument &dom, const QString values[5]) {
    QList<QDomElement> all = descriptions(dom);
    if (all.isEmpty()) {
        QDomDocument fresh;
        fresh.setContent(emptyPacket(), QDomDocument::ParseOption::UseNamespaceProcessing);
        dom = fresh;
        all = descriptions(dom);
    }
    for (QDomElement &description : all)
        for (const char *name : kFieldNames) {
            description.removeAttributeNS(kDc, QString::fromLatin1(name));
            QDomNodeList found = description.elementsByTagNameNS(kDc, QString::fromLatin1(name));
            while (!found.isEmpty()) {
                const QDomNode node = found.at(0);
                node.parentNode().removeChild(node);
                found = description.elementsByTagNameNS(kDc, QString::fromLatin1(name));
            }
        }
    QDomElement target = all.first();
    for (int i = 0; i < 5; ++i) {
        if (values[i].isEmpty()) continue;
        QDomElement property = dom.createElementNS(kDc, QStringLiteral("dc:") + QString::fromLatin1(kFieldNames[i]));
        // Title, description and rights are language alternatives; creator a sequence; subject a bag.
        const bool list = i == 1 || i == 3;
        QDomElement container = dom.createElementNS(kRdf, i == 1 ? QStringLiteral("rdf:Seq") : i == 3 ? QStringLiteral("rdf:Bag") : QStringLiteral("rdf:Alt"));
        const QStringList entries = list ? values[i].split(QLatin1Char('\n'), Qt::SkipEmptyParts) : QStringList{values[i]};
        for (const QString &entry : entries) {
            QDomElement li = dom.createElementNS(kRdf, QStringLiteral("rdf:li"));
            if (!list) li.setAttribute(QStringLiteral("xml:lang"), QStringLiteral("x-default"));
            li.appendChild(dom.createTextNode(entry));
            container.appendChild(li);
        }
        property.appendChild(container);
        target.appendChild(property);
    }
}

}  // namespace

// For an export that keeps only the authored fields: a packet with just them.
std::string omaFieldsOnlyXmp() {
    QDomDocument dom;
    const bool parsed = parse(packet(), dom);
    QString values[5];
    for (int i = 0; i < 5; ++i) values[i] = parsed ? field(dom, i) : QString();
    bool any = false;
    for (const QString &v : values) any = any || !v.isEmpty();
    if (!any) return {};
    QDomDocument fresh;
    fresh.setContent(emptyPacket(), QDomDocument::ParseOption::UseNamespaceProcessing);
    setFields(fresh, values);
    return fresh.toString(-1).toStdString();
}

// A packet holding just the five fields (UTF-8; title, creator, description, subject, rights), or
// empty when all are empty. Lists are one entry a line.
std::string omaFieldsXmpFrom(const std::string values[5]) {
    QString fields[5];
    bool any = false;
    for (int i = 0; i < 5; ++i) {
        fields[i] = QString::fromStdString(values[i]);
        any = any || !fields[i].isEmpty();
    }
    if (!any) return {};
    QDomDocument dom;
    dom.setContent(emptyPacket(), QDomDocument::ParseOption::UseNamespaceProcessing);
    setFields(dom, fields);
    return dom.toString(-1).toStdString();
}

extern "C" {

char *oma_doc_metadata_field(int index) {
    if (index < 0 || index > 4) return strdup("");
    QDomDocument dom;
    if (!parse(packet(), dom)) return strdup("");
    return strdup(field(dom, index).toUtf8().constData());
}

char **oma_doc_metadata_tags(void) {
    QDomDocument dom;
    std::vector<Tag> list;
    if (parse(packet(), dom)) list = tags(dom);
    char **out = static_cast<char **>(std::calloc(list.size() + 1, sizeof(char *)));
    if (!out) return nullptr;
    for (std::size_t i = 0; i < list.size(); ++i) out[i] = strdup(list[i].name.toUtf8().constData());
    return out;
}

void oma_doc_metadata_tags_free(char **list) {
    if (!list) return;
    for (char **p = list; *p; ++p) std::free(*p);
    std::free(list);
}

char *oma_doc_metadata_value(const char *tag) {
    if (!tag) return nullptr;
    QDomDocument dom;
    if (!parse(packet(), dom)) return nullptr;
    const QString wanted = QString::fromUtf8(tag);
    for (const Tag &t : tags(dom))
        if (t.name == wanted) return strdup(t.value.toUtf8().constData());
    return nullptr;
}

int oma_doc_set_metadata_fields(const char *const values[5], int clearOther, char *error, int errorSize) {
    const auto fail = [&](const char *why) {
        if (error && errorSize > 0) std::snprintf(error, std::size_t(errorSize), "%s", why);
        return 1;
    };
    if (!values || !oma_doc_is_open()) return fail("No document is open.");
    QString fields[5];
    for (int i = 0; i < 5; ++i) {
        if (!values[i] || std::strlen(values[i]) > 65536) return fail("A metadata field is too long or contains an invalid character.");
        fields[i] = QString::fromUtf8(values[i]);
    }
    QDomDocument dom;
    if (clearOther || !parse(packet(), dom)) dom.setContent(emptyPacket(), QDomDocument::ParseOption::UseNamespaceProcessing);
    setFields(dom, fields);
    return oma_core_set_xmp(dom.toString(-1).toUtf8().constData(), "File Information") ? fail("The metadata could not be updated.") : 0;
}

}  // extern "C"
