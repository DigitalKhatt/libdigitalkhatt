import Foundation
import PDFKit

struct LayoutText: Decodable {
    let pages: [[String]]
}

let arguments = CommandLine.arguments
let pdf = URL(fileURLWithPath: arguments[1])
let layout = URL(fileURLWithPath: arguments[2])
let expected = try JSONDecoder().decode(LayoutText.self, from: Data(contentsOf: layout))
guard let document = PDFDocument(url: pdf), document.pageCount == expected.pages.count else {
    fatalError("PDFKit could not open both exported pages")
}

func checkSearch(_ phrase: String, on pageIndex: Int) {
    guard let page = document.page(at: pageIndex),
          let extracted = page.string, extracted.contains(phrase) else {
        fatalError("PDFKit did not extract \(phrase) on page \(pageIndex + 1)")
    }
    guard let match = document.findString(phrase, withOptions: [.literal]).first(where: {
        $0.pages.contains(page)
    }), !match.bounds(for: page).isEmpty, match.string?.contains(phrase) == true else {
        fatalError("PDFKit did not return selectable text for \(phrase)")
    }
}

checkSearch(expected.pages[0][0], on: 0)
checkSearch(expected.pages[0][1].split(separator: " ").prefix(2).joined(separator: " "), on: 0)
checkSearch("بِٱلْغَيْبِ وَيُقِيمُونَ", on: 1)
let verseWithCGJ = expected.pages[1].flatMap { $0.split(separator: " ") }.first { $0.unicodeScalars.contains("\u{034F}") }!
checkSearch(String(verseWithCGJ), on: 1)
