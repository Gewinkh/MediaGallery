// mg_plistgen - traegt beim Bau die Dateitypen ins Info.plist des macOS-Bundles ein, das Gegenstueck zur
// `.desktop`-Datei unter Linux: dieselben Endungen (`MediaItem::endungen`), dazu Ordner.
// Aufruf: mg_plistgen <Info.plist>
#import <Foundation/Foundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "media/MediaItem.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace {

struct Art {
    std::vector<MediaType> typen;
    NSString* name;
    NSString* rolle;
    UTType* eltern;
    bool ueberEndung;   // Endungen ohne Systemtyp ueber die Endung selbst beanspruchen
};

//  Beansprucht wird der Elterntyp, nicht der genaue: ein genauer Typ schlaegt beim Standardprogramm jeden
//  allgemeinen, auch mit `Alternate` - `.cr2` waere Preview, `.flac` QuickTime, `.f90` TextEdit abhanden
//  gekommen. Der Spieler nimmt Ton wie Bild, `.rm` steht bei den Tonformaten, ist fuer das System ein Film.
//  Textendungen ohne Systemtyp (`.rs`, `.sql`) bleiben draussen wie unter Linux: dort beanspruchen Editoren
//  sie ebenfalls ueber die Endung, und wer dann Standard wird, entscheidet das System unvorhersehbar.
std::vector<Art> arten() {
    return {
        { { MediaType::Image },                    @"Image",           @"Editor", UTTypeImage, false },
        { { MediaType::Video, MediaType::Audio },  @"Audio and Video", @"Viewer", UTTypeAudiovisualContent, true },
        { { MediaType::Pdf },                      @"PDF Document",    @"Editor", UTTypePDF, false },
        { { MediaType::Docx },                     @"Word Document",   @"Editor",
          [UTType typeWithIdentifier:@"org.openxmlformats.wordprocessingml.document"], false },
        { { MediaType::Text },                     @"Text",            @"Editor", UTTypeText, false },
    };
}

NSDictionary* eintrag(NSString* name, NSString* rolle, NSString* schluessel, NSArray* werte) {
    //  `Alternate`: die App erscheint unter "Oeffnen mit", nimmt aber keinem anderen Programm den Vorrang.
    return @{ @"CFBundleTypeName": name, @"CFBundleTypeRole": rolle,
              @"LSHandlerRank": @"Alternate", schluessel: werte };
}

}  // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc != 2) {
            std::fprintf(stderr, "Aufruf: mg_plistgen <Info.plist>\n");
            return 2;
        }
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];
        NSData* roh = [NSData dataWithContentsOfURL:url];
        NSError* fehler = nil;
        NSMutableDictionary* plist = roh ? [NSPropertyListSerialization propertyListWithData:roh
            options:NSPropertyListMutableContainersAndLeaves format:nullptr error:&fehler] : nil;
        if (![plist isKindOfClass:[NSMutableDictionary class]]) {
            std::fprintf(stderr, "mg_plistgen: %s nicht lesbar\n", argv[1]);
            return 1;
        }

        NSMutableArray* typen = [NSMutableArray array];
        QStringList ohneTyp;
        for (const Art& art : arten()) {
            bool bekannt = false;
            NSMutableArray* endungen = [NSMutableArray array];
            for (const QString& e : MediaItem::supportedExtensions()) {
                const MediaType typ = MediaItem::detectType(QStringLiteral("x.") + e);
                if (std::find(art.typen.begin(), art.typen.end(), typ) == art.typen.end()) continue;
                NSString* ext = e.toNSString();
                UTType* t = [UTType typeWithFilenameExtension:ext];
                //  Eine Endung, die das System nicht kennt, bekommt nur einen erfundenen `dyn.`-Typ: dann
                //  ueber die Endung selbst beanspruchen.
                if (!t || t.dynamic) {
                    if (art.ueberEndung) [endungen addObject:ext];
                    else ohneTyp.append(e + QStringLiteral(" (kein Systemtyp)"));
                }
                //  `.spx` ist fuer das System kein Ton, sondern ein Systembericht: nicht unter fremder Art.
                else if ([t conformsToType:art.eltern]) bekannt = true;
                else ohneTyp.append(e + QStringLiteral(" (") + QString::fromNSString(t.identifier) + u')');
            }
            if (bekannt)
                [typen addObject:eintrag(art.name, art.rolle, @"LSItemContentTypes", @[ art.eltern.identifier ])];
            if (endungen.count > 0)
                [typen addObject:eintrag(art.name, art.rolle, @"CFBundleTypeExtensions", endungen)];
        }
        [typen addObject:eintrag(@"Folder", @"Viewer", @"LSItemContentTypes", @[ UTTypeFolder.identifier ])];
        plist[@"CFBundleDocumentTypes"] = typen;

        if (!ohneTyp.isEmpty())
            std::fprintf(stdout, "mg_plistgen: nicht eingetragen: %s\n",
                         qPrintable(ohneTyp.join(u' ')));
        NSData* aus = [NSPropertyListSerialization dataWithPropertyList:plist
            format:NSPropertyListXMLFormat_v1_0 options:0 error:&fehler];
        if (!aus || ![aus writeToURL:url options:NSDataWritingAtomic error:&fehler]) {
            std::fprintf(stderr, "mg_plistgen: %s nicht schreibbar\n", argv[1]);
            return 1;
        }
    }
    return 0;
}
