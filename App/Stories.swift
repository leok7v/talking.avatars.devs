import Foundation

enum Stories {

    static let bank: [(age: Int, label: String, items: [String])] = [
        (5, "5", [
            "Tell me a story about my teddy bear waking up at night.",
            "Tell me a story about a tiny dragon who loves snacks.",
            "Tell me a story about a puppy learning to be brave.",
            "Tell me a story about toys having a party in the dark.",
            "Tell me a story about a lost bunny finding its way home.",
        ]),
        (6, "6", [
            "Tell me a story about a kitten who wants to fly.",
            "Tell me a story about a magic crayon that draws real things.",
            "Tell me a story about a duck who is afraid of water.",
            "Tell me a story about a friendly monster under the bed.",
            "Tell me a story about a snail who races a turtle.",
        ]),
        (7, "7", [
            "Tell me a story about two best friends building a fort.",
            "Tell me a story about a treasure hunt in the backyard.",
            "Tell me a story about a kid who finds a talking robot.",
            "Tell me a story about a silly mix-up at a birthday party.",
            "Tell me a story about a hamster who escapes its cage.",
        ]),
        (8, "8", [
            "Tell me a story about the mystery of the missing cookies.",
            "Tell me a story about a video game that comes to life.",
            "Tell me a story about a dog who solves a neighborhood case.",
            "Tell me a story about kids who find a map to treasure.",
            "Tell me a story about a clumsy wizard learning a spell.",
        ]),
        (9, "9", [
            "Tell me a story about a secret club with a hidden door.",
            "Tell me a story about a kid who joins a big soccer game.",
            "Tell me a story about a young inventor and a wild machine.",
            "Tell me a story about solving a mystery at school.",
            "Tell me a story about a quest to find a lost dragon egg.",
        ]),
        (10, "10", [
            "Tell me a story about a kid training to win a contest.",
            "Tell me a story about explorers in a forgotten cave.",
            "Tell me a story about a robot that wants to learn to draw.",
            "Tell me a story about standing up for a friend at school.",
            "Tell me a story about a map that changes overnight.",
        ]),
        (11, "11", [
            "Tell me a story about a new kid who finds where they fit.",
            "Tell me a story about an underdog team that wins it all.",
            "Tell me a story about a comic that starts to come true.",
            "Tell me a story about a band that plays one big show.",
            "Tell me a story about a small invention that helps a town.",
        ]),
        (12, "12", [
            "Tell me a story about a clever plan that nearly goes wrong.",
            "Tell me a story about friends who fall out and make up.",
            "Tell me a story about a hidden talent shown at a contest.",
            "Tell me a story about an explorer mapping an unknown island.",
            "Tell me a story about an underdog who outsmarts a bully.",
        ]),
        (13, "13-14", [
            "Tell me a story about finding your people in a new place.",
            "Tell me a story about a misunderstanding that goes viral.",
            "Tell me a story about standing up for what is fair.",
            "Tell me a story about a first time on a real stage.",
            "Tell me a story about an unlikely friendship that grows.",
        ]),
        (15, "15-17", [
            "Tell me a story about chasing a dream no one believes in.",
            "Tell me a story about a first job that changes everything.",
            "Tell me a story about a road trip that tests a friendship.",
            "Tell me a story about finding the courage to be yourself.",
            "Tell me a story about a choice that shapes the future.",
        ]),
        (18, "18-20", [
            "Tell me a story about the first week living far from home.",
            "Tell me a story about a late-night idea that becomes real.",
            "Tell me a story about reinventing yourself in a new city.",
            "Tell me a story about friends who drift and reunite.",
            "Tell me a story about a leap of faith that pays off.",
        ]),
        (21, "21+", [
            "Tell me a story about a first real job and a big mistake.",
            "Tell me a story about roommates who become a found family.",
            "Tell me a story about chasing a passion on the weekends.",
            "Tell me a story about a small risk that opens a door.",
            "Tell me a story about figuring out what really matters.",
        ]),
        (25, "25+", [
            "Tell me a story about a career bet that changes a life.",
            "Tell me a story about a trip that rewrites someone's plans.",
            "Tell me a story about an old friendship worth saving.",
            "Tell me a story about chasing a goal others gave up on.",
            "Tell me a story about finding balance in a busy life.",
        ]),
        (30, "30+", [
            "Tell me a story about a bold pivot to a new path.",
            "Tell me a story about rediscovering a long-lost hobby.",
            "Tell me a story about a family that builds a new home.",
            "Tell me a story about finding time for what matters most.",
            "Tell me a story about a small choice with a big ripple.",
        ]),
        (40, "40+", [
            "Tell me a story about a dream picked up after many years.",
            "Tell me a story about three generations under one roof.",
            "Tell me a story about a journey to a place long imagined.",
            "Tell me a story about mastering something later in life.",
            "Tell me a story about a quiet act that changes a family.",
        ]),
        (50, "50+", [
            "Tell me a story about a surprising second act in life.",
            "Tell me a story about a mentor and the person they shape.",
            "Tell me a story about an adventure that begins at sixty.",
            "Tell me a story about a legacy passed to the next hands.",
            "Tell me a story about a long journey across the open sea.",
        ]),
        (60, "60+", [
            "Tell me a story about a grandparent and a curious child.",
            "Tell me a story about a garden that brings a town together.",
            "Tell me a story about a memory worth passing down.",
            "Tell me a story about an old friendship found again.",
            "Tell me a story about wisdom shared at the right time.",
        ]),
    ]

    // A random prompt from the band matching the child's age, falling back to
    // the whole bank when the age has no exact band.
    static func randomPrompt(forAge age: Int) -> String {
        let band = bank.first { section in section.age == age }?.items
        let pool = band ?? bank.flatMap { section in section.items }
        return pool.randomElement() ?? "Tell me a short story."
    }
}
