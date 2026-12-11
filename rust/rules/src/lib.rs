//! MKW on the shared NPLN engine: MKWMP's identity ([`PRODUCT`]) and the game's rules ([`WorldRules`]).

pub mod referee;

use lobby::value::{Document, Fields, Value};
use lobby::wire::{self, Msg};
use lobby::{msgs, GameRules, GroupWrite, SessionRules};

use referee::Referee;

/// MKWMP's names. They are on the wire and on disk since its first release, so they never change: seat tickets start
/// with `mkw1.`, user ids come from `mkwmp-user/<gamertag>`, the server reads `MKWMP_*` and keeps its files in
/// `mkwmp-data`. Only the directory knows the game by another id (`game`), since 2026-12.
pub const PRODUCT: product::Product =
    product::Product { name: "MKWRecompMP", id: "mkwmp", game: "mkwrecompmp", ticket_prefix: "mkw1", env_prefix: "MKWMP", version: env!("CARGO_PKG_VERSION") };

/// The tenant the game signs in to.
pub const TENANT: &str = "tenants/t-e96531c6-lp1";

/// Players in a full lobby.
const PLAYERS: usize = 24;

/// Game versions the lobby keeps apart. 1.0.0 and 1.8.0: Pia's header version byte differs (0x0F vs 0x10) and each
/// drops the other's packets. 1.8.0 and 1.9.0 share Pia's bytes but not the game's: kept apart too, as the game's own
/// matchmaking does (its `batching_key` starts with the rom id).
pub const GAME_100: &str = "1.0.0";
pub const GAME_180: &str = "1.8.0";
pub const GAME_190: &str = "1.9.0";
/// The rom ids ("cv<N>", the Player's `rom_id`) seen live, and their versions.
const ROMS: &[(&str, &str)] = &[("cv1", GAME_100), ("cv13", GAME_180), ("cv14", GAME_190)];
/// Every rom id that is no rom id.
const UNKNOWN_ROM: &str = "unknown-rom";

const PLAYER_STATIC: &str = "docs/PlayerStatic/";

/// The version of a rom id. One with no row in [`ROMS`] is a version of its own: a newer game meets only its own.
fn rom_key(rom: &str) -> &'static str {
    if let Some((_, game)) = ROMS.iter().find(|(r, _)| *r == rom) {
        return game;
    }
    // A dot is refused: "1.8.0" as a rom id must not name the version.
    if rom.contains('.') {
        return UNKNOWN_ROM;
    }
    msgs::build_key(rom).unwrap_or(UNKNOWN_ROM)
}

/// Whether a version has 1.8.0's protocol additions (GameSession size fields, the extra rating keys, user session
/// counts in results): every version but 1.0.0.
pub fn npln_147(game: Option<&str>) -> bool {
    game.is_some_and(|g| g != GAME_100)
}

/// Is `name` the PlayerStatic of this member (by its number, or by its user id)? `None`: no PlayerStatic.
fn own_player_static(name: &str, writer: &str, ussid: u32) -> Option<bool> {
    let id = name.strip_prefix(PLAYER_STATIC)?;
    Some(id == writer || id.parse::<u32>().is_ok_and(|n| n == ussid))
}

/// MKW's rules.
pub struct WorldRules;

impl GameRules for WorldRules {
    fn default_tenant(&self) -> &str {
        TENANT
    }

    /// Keyed by `rom_id` ("cv<N>"). Without one, 1.8.0's `npln_user_id` still says 1.8.0.
    fn build_of(&self, player: &[u8]) -> Option<&'static str> {
        let attrs = msgs::player_attributes(player)?;
        match attrs.get("rom_id").and_then(Value::as_str) {
            Some(rom) => Some(rom_key(rom)),
            None => attrs.contains("npln_user_id").then_some(GAME_180),
        }
    }

    /// The configs 1.8.0 added (mode 7): their capacity and referee rules are not known yet.
    fn supports_mode(&self, mode: &str) -> bool {
        !mode.starts_with("Clutch")
    }

    fn default_room_mode(&self) -> &str {
        "Private24"
    }

    /// Every mode of the game holds 24.
    fn capacity(&self, _mode: &str) -> Option<usize> {
        Some(PLAYERS)
    }

    /// Always: players meet in one lobby until it is full, and no server setting changes that.
    fn fills_lobbies(&self, _mode: &str) -> bool {
        true
    }

    /// CANCELLED, as every released lobby answers. The game probably takes the engine's own answer (the ticket as cancelled,
    /// and OK) too, but was never seen to.
    fn cancelled_search_status(&self) -> Option<u32> {
        Some(lobby::code::CANCELLED)
    }

    /// The creator's own attributes (`rom_id`, `course_id`, `user_name`) plus the integer `rule` = 3 (a group lobby
    /// with the course vote). The game never writes `rule`; without it a joiner reads rule 0, a public race lobby, and
    /// stalls on its way in. Attributes = `{1: entry{1 key, 2 Value}}`.
    fn room_attributes(&self, _mode: &str, mut attributes: Vec<u8>) -> Vec<u8> {
        let has = wire::repeated_bytes(&attributes, 1)
            .is_ok_and(|es| es.iter().any(|e| wire::str_field(e, 1).ok().flatten().as_deref() == Some("rule")));
        if !has {
            let entry = Msg::new().bytes(1, "rule").msg(2, &Value::Int(3).encode());
            attributes.extend(Msg::new().msg(1, &entry).into_bytes());
        }
        attributes
    }

    /// 1.8.0 fails its per-frame seat check when the size is missing; 1.0.0 never read it and still gets none.
    fn sized_assignment(&self, build: Option<&str>) -> bool {
        npln_147(build)
    }

    fn session(&self, lobby: &str, _mode: &str, build: Option<&'static str>) -> Box<dyn SessionRules> {
        let mut referee = Referee::new(lobby);
        referee.session_count = npln_147(build);
        Box::new(WorldSession { referee })
    }

    /// `PlayerStatic/<n>` carries the name others see: only the member it is named after may write it, so nobody puts a
    /// name or a station id on another seat.
    fn may_write(&self, name: &str, writer: &str, ussid: u32) -> bool {
        own_player_static(name, writer, ussid).unwrap_or(true)
    }

    fn name_field(&self, name: &str, writer: &str, ussid: u32) -> Option<&'static str> {
        own_player_static(name, writer, ussid)?.then_some("name")
    }

    /// The `Companion` document: `companion_state` 3 = follower of `leader_user_id`; 0 (none), 1 and 2 (leader) end a
    /// follower's bond.
    fn group_write(&self, name: &str, fields: &Fields) -> Option<GroupWrite> {
        if !name.contains("Companion") {
            return None;
        }
        match fields.get("companion_state").and_then(Value::as_int)? {
            3 => fields.get("leader_user_id").and_then(Value::as_str).filter(|l| !l.is_empty()).map(|l| GroupWrite::Follow(l.to_owned())),
            _ => Some(GroupWrite::Leave),
        }
    }

    /// The rating document: 1500 is the game's own default. 1.8.0 also reads the other fields unguarded, and a missing
    /// RatingCoefficient would read 0.0. 1.0.0 gets exactly what it always did.
    fn stored_document(&self, _name: &str, build: Option<&str>) -> Fields {
        let fields = Fields::new().with("Rating", Value::Double(1500.0));
        if !npln_147(build) {
            return fields;
        }
        fields
            .with("RaceCount", Value::Int(0))
            .with("RatingDisplay", Value::Int(1500))
            .with("RatingCoefficient", Value::Double(1.0))
            .with("DriverId", Value::Int(0))
            .with("StickerId", Value::Int(0))
    }
}

/// One lobby's referee as the engine's session rules.
#[derive(Debug)]
struct WorldSession {
    referee: Referee,
}

impl SessionRules for WorldSession {
    fn on_write(&mut self, name: &str, fields: &Fields, members: &[u32], now: f64) -> Vec<Document> {
        self.referee.on_write(name, fields, members, now as u64, now).map(|v| v.doc).into_iter().collect()
    }
    fn on_leave(&mut self, ussid: u32, now: f64) -> Vec<Document> {
        self.referee.retire(ussid, now as u64, now).into_iter().map(|v| v.doc).collect()
    }
    fn tick(&mut self, now: f64) -> Vec<Document> {
        self.referee.tick(now as u64, now).into_iter().map(|v| v.doc).collect()
    }
    fn in_event(&self) -> bool {
        self.referee.in_event()
    }
    fn keeps(&self, name: &str) -> bool {
        name.starts_with("docs/@@Referee")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_names_players_and_servers_depend_on() {
        assert_eq!((PRODUCT.id, PRODUCT.ticket_prefix, PRODUCT.env_prefix), ("mkwmp", "mkw1", "MKWMP"));
        assert_eq!(PRODUCT.game, "mkwrecompmp");
        product::install(PRODUCT);
        // uuid5(URL, "mkwmp-user/" + lowercase name): what the mod computes too (native/probe/src/uuid5.h).
        let want = uuid::Uuid::new_v5(&uuid::Uuid::NAMESPACE_URL, b"mkwmp-user/alex").to_string();
        assert_eq!(lobby::users::ticket_user_id("Alex"), want);
        assert_eq!(WorldRules.user_id(TENANT, &want), want, "whole, as always");
        assert_eq!(lobby::users::second_local_token(), "eyJhbGciOiJub25lIn0.eyJzdWIiOiJta3dtcC1sb2NhbC0yIiwiaXNzIjoibWt3bXAifQ.");
    }

    #[test]
    fn versions_from_attributes() {
        let p = |attrs: Fields| Msg::new().bytes(1, "u").msg(2, &attrs.encode()).into_bytes();
        let of = |attrs: &Fields| WorldRules.build_of(&p(attrs.clone()));
        let v100 = Fields::new().with("rom_id", Value::str("cv1")).with("batching_key", Value::str("cv1_world0")).with("course_id", Value::Int(3));
        assert_eq!(of(&v100), Some(GAME_100));
        let v180 = v100.with("rom_id", Value::str("cv13")).with("npln_user_id", Value::str("abc")).with("clutch_id", Value::str(""));
        assert_eq!(of(&v180), Some(GAME_180));
        assert_eq!(of(&v180.clone().with("rom_id", Value::str("cv14"))), Some(GAME_190));
        // A rom id with no row is a version of its own: never 1.8.0's, the same key every time.
        assert_eq!(of(&v180.clone().with("rom_id", Value::str("cv99"))), Some("cv99"));
        for bad in ["bad id!", "1.8.0", ""] {
            assert_eq!(of(&v180.clone().with("rom_id", Value::str(bad))), Some(UNKNOWN_ROM), "{bad:?}");
        }
        assert!(npln_147(Some("cv99")) && npln_147(Some(GAME_180)) && !npln_147(Some(GAME_100)) && !npln_147(None));
        // No rom id: npln_user_id still says 1.8.0.
        let mut no_rom = v180;
        no_rom.remove("rom_id");
        assert_eq!(of(&no_rom), Some(GAME_180));
        assert_eq!(WorldRules.build_of(&Msg::new().bytes(1, "u").into_bytes()), None);
        assert_eq!(WorldRules.build_of(b""), None);
    }

    /// Released mods (1.9.x) keep a ticket in 520 bytes and cut a longer one without a word.
    #[test]
    fn the_longest_ticket_fits_released_mods() {
        product::install(PRODUCT);
        let key = ticket::Issuer::new("infinity-k99", ed25519_dalek::SigningKey::from_bytes(&[7; 32]));
        let ticket = key.sign(ticket::Claims {
            v: 1,
            iss: "S".repeat(64),
            kid: String::new(),
            sid: "0123456789abcdef0123456789abcdef".into(),
            name: "Player_One-16chr".into(),
            iat: 1_800_000_000,
            exp: 1_800_043_200,
        });
        assert!(ticket.starts_with("mkw1.") && ticket.len() <= 512, "{} bytes", ticket.len());
    }

    #[test]
    fn modes_and_rating_documents() {
        assert!(!WorldRules.supports_mode("Clutch24") && !WorldRules.supports_mode("ClutchSurvival24") && WorldRules.supports_mode("Normal24"));
        let doc = |g| WorldRules.stored_document("n", g);
        assert_eq!(doc(Some(GAME_100)), doc(None));
        assert_eq!(doc(None), Fields::new().with("Rating", Value::Double(1500.0)));
        assert!(doc(Some(GAME_180)).contains("RatingCoefficient"));
    }

    #[test]
    fn a_player_static_is_its_own_member_s() {
        for (name, own) in [("docs/PlayerStatic/7", true), ("docs/PlayerStatic/uid", true), ("docs/PlayerStatic/8", false)] {
            assert_eq!(WorldRules.may_write(name, "uid", 7), own, "{name}");
            assert_eq!(WorldRules.name_field(name, "uid", 7), own.then_some("name"), "{name}");
        }
        assert!(WorldRules.may_write("docs/Companion/7", "uid", 8));
        assert_eq!(WorldRules.name_field("docs/Companion/7", "uid", 7), None);
    }

    #[test]
    fn a_room_gets_the_group_rule_once() {
        let once = WorldRules.room_attributes("Private24", Fields::new().with("rom_id", Value::str("cv13")).encode().into_bytes());
        assert_eq!(Fields::decode(&once).unwrap().get("rule"), Some(&Value::Int(3)));
        assert_eq!(WorldRules.room_attributes("Private24", once.clone()), once);
    }
}
