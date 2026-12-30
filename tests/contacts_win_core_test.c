// clang -std=c23 -O2 -Wall -Wextra -Werror tests/contacts_win_core_test.c -o .build/contacts_win_core_test
// Pure parser checks for Windows Contacts (.contact XML and vCard 2.1/3.0). No Win32 or filesystem.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../libs/switchblade_host/win/contacts_win_core.h"

static void assert_eq(const char *got, const char *want, const char *what) {
    const char *g = got ? got : "";
    if (strcmp(g, want) != 0) {
        fprintf(stderr, "FAIL (%s)\n--- got ---\n%s\n--- want ---\n%s\n", what, g, want);
        abort();
    }
}

static void test_contact_xml_schema_fields(void) {
    static const char xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<c:contact c:Version=\"1\" xmlns:c=\"http://schemas.microsoft.com/Contact\">\n"
        "  <c:DateCollection>\n"
        "    <c:Date c:ElementID=\"0\"><c:Value>2015-08-20T00:00:00Z</c:Value>\n"
        "      <c:LabelCollection><c:Label>wab:Anniversary</c:Label></c:LabelCollection></c:Date>\n"
        "    <c:Date c:ElementID=\"1\"><c:Value>1990-05-12T00:00:00Z</c:Value>\n"
        "      <c:LabelCollection><c:Label>wab:Birthday</c:Label></c:LabelCollection></c:Date>\n"
        "  </c:DateCollection>\n"
        "  <c:NameCollection><c:Name c:ElementID=\"2\"><c:NickName>Annie</c:NickName>"
        "<c:FormattedName>Ann Example</c:FormattedName>\n"
        "    <c:FamilyName>Example</c:FamilyName><c:GivenName>Ann</c:GivenName></c:Name></c:NameCollection>\n"
        "  <c:PhysicalAddressCollection><c:PhysicalAddress c:ElementID=\"3\">"
        "<c:Country>USA</c:Country><c:PostalCode>98052</c:PostalCode>\n"
        "    <c:Region>WA</c:Region><c:Locality>Redmond</c:Locality><c:Street>1 Main St</c:Street>\n"
        "    <c:LabelCollection><c:Label>Business</c:Label></c:LabelCollection>"
        "</c:PhysicalAddress></c:PhysicalAddressCollection>\n"
        "  <c:PhoneNumberCollection><c:PhoneNumber c:ElementID=\"4\"><c:Number>425 555 0100</c:Number>\n"
        "    <c:LabelCollection><c:Label>Cellular</c:Label></c:LabelCollection>"
        "</c:PhoneNumber></c:PhoneNumberCollection>\n"
        "  <c:PositionCollection><c:Position c:ElementID=\"5\">"
        "<c:Company>Contoso</c:Company><c:JobTitle>Engineer</c:JobTitle>\n"
        "    <c:LabelCollection><c:Label>Business</c:Label></c:LabelCollection>"
        "</c:Position></c:PositionCollection>\n"
        "</c:contact>\n";

    SbOut out;
    sb_out_init(&out);
    sb_contact_from_xml(xml, "card", &out);
    assert_eq(
        out.p,
        "C\tcard\tAnn Example\tAnn\tExample\tAnnie\tContoso\tEngineer\t1990\t5\t12\tcard\n"
        "P\tcellular\t425 555 0100\n"
        "A\tbusiness\t1 Main St\\nRedmond, WA 98052\\nUSA\n",
        "contact xml schema fields");
    free(out.p);
}

static void test_contact_xml_anniversary_org_and_modifiers(void) {
    static const char xml[] =
        "<c:contact xmlns:c=\"http://schemas.microsoft.com/Contact\">"
        "  <c:DateCollection><c:Date><c:Value>2018-09-01T00:00:00Z</c:Value>"
        "    <c:LabelCollection><c:Label>wab:Anniversary</c:Label></c:LabelCollection></c:Date></c:DateCollection>"
        "  <c:NameCollection><c:Name><c:FormattedName>Pat Sample</c:FormattedName></c:Name></c:NameCollection>"
        "  <c:PositionCollection><c:Position/>"
        "    <c:Position><c:Organization>IEEE</c:Organization><c:JobTitle>Fellow</c:JobTitle></c:Position>"
        "  </c:PositionCollection>"
        "  <c:EmailAddressCollection><c:EmailAddress><c:Address>pat@example.org</c:Address>"
        "    <c:Type>SMTP</c:Type>"
        "    <c:LabelCollection><c:Label>Preferred</c:Label><c:Label>Personal</c:Label></c:LabelCollection>"
        "  </c:EmailAddress></c:EmailAddressCollection>"
        "  <c:PhoneNumberCollection><c:PhoneNumber><c:Number>555 0199</c:Number>"
        "    <c:LabelCollection><c:Label>Preferred</c:Label><c:Label>Voice</c:Label><c:Label>Personal</c:Label></c:LabelCollection>"
        "  </c:PhoneNumber></c:PhoneNumberCollection>"
        "</c:contact>";

    SbOut out;
    sb_out_init(&out);
    sb_contact_from_xml(xml, "pat.contact", &out);
    assert_eq(
        out.p,
        "C\tpat.contact\tPat Sample\t\t\t\tIEEE\tFellow\t0\t0\t0\tpat.contact\n"
        "E\tpersonal\tpat@example.org\n"
        "P\tpersonal\t555 0199\n",
        "contact xml anniversary ignored, text org, label modifiers");
    free(out.p);
}

static void test_contact_xml_entity_spacing(void) {
    static const char xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<c:contact c:Version=\"1\" xmlns:c=\"http://schemas.microsoft.com/Contact\">\n"
        "  <c:NameCollection><c:Name c:ElementID=\"1\">"
        "    <c:FormattedName>Tom &amp; Ann Lee</c:FormattedName>"
        "    <c:NickName>Ann &quot;Annie&quot; Lee</c:NickName>"
        "  </c:Name></c:NameCollection>\n"
        "  <c:PositionCollection><c:Position>"
        "    <c:Company>  Tom  \n  &#38;   Ann  </c:Company>"
        "    <c:JobTitle>R&amp;D &lt;Lead&gt; &#x26; Ops</c:JobTitle>"
        "  </c:Position></c:PositionCollection>\n"
        "  <c:PhysicalAddressCollection>"
        "    <c:PhysicalAddress c:ElementID=\"2\"><c:Country>USA</c:Country><c:PostalCode>98052</c:PostalCode>"
        "      <c:Street>5th &amp; Main St</c:Street></c:PhysicalAddress>"
        "    <c:PhysicalAddress c:ElementID=\"3\"><c:Street>AT&amp;T Way</c:Street></c:PhysicalAddress>"
        "  </c:PhysicalAddressCollection>\n"
        "</c:contact>\n";

    SbOut out;
    sb_out_init(&out);
    sb_contact_from_xml(xml, "tom.contact", &out);
    assert_eq(
        out.p,
        "C\ttom.contact\tTom & Ann Lee\t\t\tAnn \"Annie\" Lee\tTom & Ann\tR&D <Lead> & Ops\t0\t0\t0\ttom.contact\n"
        "A\taddress\t5th & Main St\\n 98052\\nUSA\n"
        "A\taddress\tAT&T Way\n",
        "contact xml entity spacing");
    free(out.p);

    // Unknown entities and whitespace character references must not produce double or leading spaces.
    const char *ws = " &#32; Tom &#32; &bogus; Ann &#10; ";
    char *decoded = sb_xml_text_range(ws, ws + strlen(ws));
    assert_eq(decoded, "Tom Ann", "entity whitespace collapse");
    free(decoded);
}

static void test_vcard_21_quoted_printable(void) {
    static const char vcf21[] =
        "BEGIN:VCARD\r\n"
        "VERSION:2.1\r\n"
        "N;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:M=C3=BCller;J=C3=B6rg;;;\r\n"
        "FN;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:J=C3=B6rg M=C3=BCller\r\n"
        "TEL;CELL:+49 170 5550100\r\n"
        "ADR;HOME;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:;;Hauptstra=C3=9Fe 5=0D=0AHinterhaus;=\r\n"
        "K=C3=B6ln;;50667;Germany\r\n"
        "END:VCARD\r\n";

    static const char vcf30[] =
        "BEGIN:VCARD\n"
        "VERSION:3.0\n"
        "N:M\xC3\xBCller;J\xC3\xB6rg;;;\n"
        "FN:J\xC3\xB6rg M\xC3\xBCller\n"
        "TEL;TYPE=CELL:+49 170 5550100\n"
        "ADR;TYPE=HOME:;;Hauptstra\xC3\x9F" "e 5\\nHinterhaus;K\xC3\xB6ln;;50667;Germany\n"
        "END:VCARD\n";

    SbOut o21, o30;
    sb_out_init(&o21);
    sb_out_init(&o30);
    sb_vcard_parse(vcf21, "card.vcf", &o21);
    sb_vcard_parse(vcf30, "card.vcf", &o30);
    assert_eq(
        o21.p,
        "C\tcard.vcf\tJ\xC3\xB6rg M\xC3\xBCller\tJ\xC3\xB6rg\tM\xC3\xBCller\t\t\t\t0\t0\t0\tcard.vcf\n"
        "P\tmobile\t+49 170 5550100\n"
        "A\thome\tHauptstra\xC3\x9F" "e 5\\nHinterhaus\\nK\xC3\xB6ln 50667\\nGermany\n",
        "vcard 2.1 quoted-printable");
    assert_eq(o21.p, o30.p, "vcard 2.1 matches vcard 3.0 control");
    free(o21.p);
    free(o30.p);
}

static void test_vcard_21_qp_edge_cases(void) {
    // Bare QUOTED-PRINTABLE, multi-line wrap (LF only), lowercase hex, encoded semicolon (=3B)
    // and equals (=3D), leading space preserved after soft break, and non-QP trailing '=' untouched.
    static const char vcf[] =
        "BEGIN:VCARD\n"
        "VERSION:2.1\n"
        "FN;QUOTED-PRINTABLE:Caf=c3=a9=\n"
        " de=\n"
        " Flore =3D 1\n"
        "ORG;ENCODING=QUOTED-PRINTABLE:A=3BB;Dept\n"
        "TITLE:a=\n"
        "TEL;HOME:555-0100\n"
        "END:VCARD\n";

    SbOut out;
    sb_out_init(&out);
    sb_vcard_parse(vcf, "edge.vcf", &out);
    assert_eq(
        out.p,
        "C\tedge.vcf\tCaf\xC3\xA9 de Flore = 1\t\t\t\tA;B\ta=\t0\t0\t0\tedge.vcf\n"
        "P\thome\t555-0100\n",
        "vcard 2.1 qp edge cases");
    free(out.p);
}

static void test_vcard_21_bare_labels(void) {
    static const char vcf21[] =
        "BEGIN:VCARD\n"
        "VERSION:2.1\n"
        "N:Lee;Ann;;;\n"
        "FN:Ann Lee\n"
        "EMAIL;PREF;INTERNET:ann@example.com\n"
        "EMAIL;INTERNET;WORK:ann@example.org\n"
        "TEL;CELL:+1 425 555 0100\n"
        "TEL;WORK;VOICE:+1 425 555 0101\n"
        "TEL;HOME:+1 425 555 0102\n"
        "TEL;PREF;VOICE;FAX:+1 425 555 0103\n"
        "ADR;HOME:;;1 Main St;Redmond;WA;98052;USA\n"
        "END:VCARD\n";

    static const char vcf30[] =
        "BEGIN:VCARD\n"
        "VERSION:3.0\n"
        "N:Lee;Ann;;;\n"
        "FN:Ann Lee\n"
        "EMAIL;TYPE=PREF,INTERNET:ann@example.com\n"
        "EMAIL;TYPE=INTERNET,WORK:ann@example.org\n"
        "TEL;TYPE=CELL:+1 425 555 0100\n"
        "TEL;TYPE=WORK,VOICE:+1 425 555 0101\n"
        "TEL;TYPE=\"HOME\":+1 425 555 0102\n"
        "TEL;TYPE=PREF;TYPE=VOICE;TYPE=FAX:+1 425 555 0103\n"
        "ADR;TYPE=HOME:;;1 Main St;Redmond;WA;98052;USA\n"
        "END:VCARD\n";

    SbOut o21, o30;
    sb_out_init(&o21);
    sb_out_init(&o30);
    sb_vcard_parse(vcf21, "ann.vcf", &o21);
    sb_vcard_parse(vcf30, "ann.vcf", &o30);
    assert_eq(
        o21.p,
        "C\tann.vcf\tAnn Lee\tAnn\tLee\t\t\t\t0\t0\t0\tann.vcf\n"
        "E\temail\tann@example.com\n"
        "E\twork\tann@example.org\n"
        "P\tmobile\t+1 425 555 0100\n"
        "P\twork\t+1 425 555 0101\n"
        "P\thome\t+1 425 555 0102\n"
        "P\tfax\t+1 425 555 0103\n"
        "A\thome\t1 Main St\\nRedmond, WA 98052\\nUSA\n",
        "vcard 2.1 bare labels");
    assert_eq(o21.p, o30.p, "vcard 2.1 labels match vcard 3.0 control");
    free(o21.p);
    free(o30.p);
}

int main(void) {
    test_contact_xml_schema_fields();
    test_contact_xml_anniversary_org_and_modifiers();
    test_contact_xml_entity_spacing();
    test_vcard_21_quoted_printable();
    test_vcard_21_qp_edge_cases();
    test_vcard_21_bare_labels();
    puts("contacts_win_core_test: ok");
    return 0;
}
