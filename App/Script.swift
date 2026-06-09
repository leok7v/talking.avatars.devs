import Foundation

enum Script {

    static let commandsIntro =
        "You can say: stop, wait, continue, faster, slower, louder, " +
        "or softer, at any time."

    static let startPrompt = "Tap the frog to start."

    static let openingLine =
        "What's going on?"

    // Spoken while the story prompt prefills, before the story streams.
    static let storyIntros = [
        "Here's a story for you.",
        "Ooh, story time!",
        "Let me tell you a story.",
        "I have a good one for you.",
    ]

    // Short sentences, short opening: first sound comes fast and each
    // sentence synthesizes quickly during the download.
    static let story =
        "An engineer walked past a pond. " +
        "A little frog called out. " +
        "\"Kiss me, and I turn into a princess!\" " +
        "The engineer smiled. " +
        "He slipped the frog into his pocket. " +
        "The frog cried, \"Kiss me! I will grant your wishes!\" " +
        "The engineer said, \"I am an engineer. " +
        "I have no time for a princess. " +
        "But a talking frog? " +
        "That is the coolest thing ever!\""

    static let additionalOpeningLines: [String] = [
        "Ready for an adventure? What's on your mind?",
        "I'm ready to play! What should we talk about?",
        "Tell me something cool you learned today.",
        "Got any fun stories to share?",
        "I've been waiting for you! What's the plan?",
        "Let's learn something new together!",
        "Do you want to hear a secret, or ask me a question?",
        "I'm all ears! What are we doing today?",
        "Ready to explore? Ask me anything!",
        "Tell me your favorite joke, or ask me one!",
        "I have my thinking cap on. What's your question?",
        "Let's chat! What is your favorite thing to do?",
    ]

    static let thinkingFillers = [
        "Give me a second…",
        "Let me think…",
        "Let me see…",
        "Good question! Let me think…",
        "Ribbit… thinking…",
        "Give me a second to think about that.",
        "Let me think about your question.",
        "Let me see if I can find the answer.",
        "That is a good question, let me think.",
        "I need a short moment to figure this out.",
        "Please wait a moment…",
        "I am thinking about your question right now.",
        "Let me hop into my thoughts for a second.",
        "I will have an answer for you very shortly.",
        "That is very interesting, give me a moment.",
        "Let me ponder that for just a little bit."
    ]

    // The fixed lines worth keeping rendered on disk; the spoken-form
    // set is what prepareUtterance sees after text munging.
    static let cachedPhrases: [String] =
        thinkingFillers + additionalOpeningLines +
        [openingLine, commandsIntro, startPrompt]

    static let cacheableSpoken: Set<String> = Set(
        cachedPhrases.map { line in
            SpeechText.spokenForm(SpeechText.cleanForDisplay(line))
        })

    static func isAffirmative(_ s: String) -> Bool {
        let t = s.lowercased()
        let yes = ["yes", "sure", "go ahead", "okay", "ok", "yeah",
                   "yep", "yup", "do it", "please do", "go for it",
                   "absolutely", "of course"]
        return yes.contains { phrase in t.contains(phrase) }
    }

}
