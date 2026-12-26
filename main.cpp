// =============================================================================
//  CAT ZERO - UCI chess engine written from scratch (v0.3.3)
//
//  - Bitboards, Make/Undo, fully legal move generation (verified with perft)
//  - Negamax / PVS alpha-beta, iterative deepening, aspiration windows
//  - Transposition table, null-move pruning, LMR, reverse futility pruning,
//    killer moves and history heuristic
//  - Quiescence search, tapered piece-square evaluation
//  - UCI protocol with a search thread (the "stop" command works while thinking)
//
//  Extra commands:  bench | perftsuite | perft <depth> | d | eval
// =============================================================================
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "third_party/fathom/tbprobe.h"

typedef uint64_t U64;
typedef uint32_t Move;

#ifndef CAT_ZERO_CAPTURE_HISTORY
#define CAT_ZERO_CAPTURE_HISTORY 0
#endif
#if CAT_ZERO_CAPTURE_HISTORY != 0 && CAT_ZERO_CAPTURE_HISTORY != 1
#error "CAT_ZERO_CAPTURE_HISTORY must be 0 or 1"
#endif

#define ENGINE_NAME "CAT ZERO"
#if CAT_ZERO_CAPTURE_HISTORY
#define ENGINE_VERSION "0.3.4-syzygy"
#else
#define ENGINE_VERSION "0.3.4-syzygy-no-caphist"
#endif

static constexpr int SYZYGY_WIN_SCORE = 20000;
static std::atomic<bool> syzygyReady{false};

// ----------------------------------------------------------------------------
//  Basics
// ----------------------------------------------------------------------------
enum Color { WHITE = 0, BLACK = 1 };
enum PieceType { PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING, NO_TYPE };
static const int NO_PIECE = 12;
enum { CR_WK = 1, CR_WQ = 2, CR_BK = 4, CR_BQ = 8 };
enum { F_EP = 1, F_CASTLE = 2, F_DOUBLE = 4 };

static const char* START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

static inline U64 bit(int s) { return 1ULL << s; }
static inline int lsb(U64 b) { return __builtin_ctzll(b); }
static inline int msb(U64 b) { return 63 - __builtin_clzll(b); }
static inline int popcnt(U64 b) { return __builtin_popcountll(b); }
static inline int popLsb(U64& b) {
    int s = lsb(b);
    b &= b - 1;
    return s;
}
static inline int typeOf(int pc) { return pc % 6; }

// Move encoding: from(6) | to(6) | promo(3) | flags(3)
static inline Move makeMoveCode(int from, int to, int promo = 0, int flags = 0) {
    return (Move)(from | (to << 6) | (promo << 12) | (flags << 15));
}
static inline int mFrom(Move m) { return m & 63; }
static inline int mTo(Move m) { return (m >> 6) & 63; }
static inline int mPromo(Move m) { return (m >> 12) & 7; }
static inline int mFlags(Move m) { return (m >> 15) & 7; }

struct MoveList {
    Move moves[256];
    int scores[256];
    int count = 0;
    inline void add(Move m) { moves[count++] = m; }
};

// ----------------------------------------------------------------------------
//  Precomputed tables
// ----------------------------------------------------------------------------
static U64 knightAtt[64], kingAtt[64], pawnAtt[2][64], rayTab[8][64];
static U64 zPiece[12][64], zPawn[2][64], zCastle[16], zEp[8], zRule50[101], zSide;
static int castleMask[64];

static U64 rngState = 0x9E3779B97F4A7C15ULL;
static U64 rnd() {
    rngState ^= rngState >> 12;
    rngState ^= rngState << 25;
    rngState ^= rngState >> 27;
    return rngState * 0x2545F4914F6CDD1DULL;
}

static void initTables() {
    // directions: N, NE, E, SE, S, SW, W, NW
    static const int DR[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static const int DF[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    static const int KN[8][2] = {{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}};
    for (int s = 0; s < 64; s++) {
        int r = s >> 3, f = s & 7;
        knightAtt[s] = kingAtt[s] = 0;
        pawnAtt[0][s] = pawnAtt[1][s] = 0;
        for (int k = 0; k < 8; k++) {
            int rr = r + KN[k][0], ff = f + KN[k][1];
            if (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) knightAtt[s] |= bit(rr * 8 + ff);
        }
        for (int d = 0; d < 8; d++) {
            int rr = r + DR[d], ff = f + DF[d];
            if (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) kingAtt[s] |= bit(rr * 8 + ff);
            U64 b = 0;
            while (rr >= 0 && rr < 8 && ff >= 0 && ff < 8) {
                b |= bit(rr * 8 + ff);
                rr += DR[d];
                ff += DF[d];
            }
            rayTab[d][s] = b;
        }
        if (r < 7) {
            if (f > 0) pawnAtt[WHITE][s] |= bit(s + 7);
            if (f < 7) pawnAtt[WHITE][s] |= bit(s + 9);
        }
        if (r > 0) {
            if (f > 0) pawnAtt[BLACK][s] |= bit(s - 9);
            if (f < 7) pawnAtt[BLACK][s] |= bit(s - 7);
        }
    }
    for (int p = 0; p < 12; p++)
        for (int s = 0; s < 64; s++) zPiece[p][s] = rnd();
    for (int color = 0; color < 2; color++)
        for (int s = 0; s < 64; s++) zPawn[color][s] = rnd();
    for (int i = 0; i < 16; i++) zCastle[i] = rnd();
    for (int i = 0; i < 8; i++) zEp[i] = rnd();
    for (int i = 0; i <= 100; i++) zRule50[i] = rnd();
    zSide = rnd();
    for (int s = 0; s < 64; s++) castleMask[s] = 15;
    castleMask[0] &= ~CR_WQ;
    castleMask[4] &= ~(CR_WK | CR_WQ);
    castleMask[7] &= ~CR_WK;
    castleMask[56] &= ~CR_BQ;
    castleMask[60] &= ~(CR_BK | CR_BQ);
    castleMask[63] &= ~CR_BK;
}

// Sliding attacks (classic ray method; will be replaced by magic bitboards later)
static inline U64 rayAtt(int d, int s, U64 occ) {
    U64 a = rayTab[d][s];
    U64 blk = a & occ;
    if (blk) {
        int b = (d <= 2 || d == 7) ? lsb(blk) : msb(blk);
        a ^= rayTab[d][b];
    }
    return a;
}
static inline U64 bishopAttSlow(int s, U64 occ) { return rayAtt(1, s, occ) | rayAtt(3, s, occ) | rayAtt(5, s, occ) | rayAtt(7, s, occ); }
static inline U64 rookAttSlow(int s, U64 occ) { return rayAtt(0, s, occ) | rayAtt(2, s, occ) | rayAtt(4, s, occ) | rayAtt(6, s, occ); }

// ---- Magic bitboards: the magic numbers were found offline, the tables are built at startup ----
static const U64 ROOK_MAGICS[64] = {
0x0280008420400018ULL, 0x0280200080400010ULL, 0x4100081420010040ULL, 0x8200104008200600ULL,
0x1080040002080081ULL, 0x2880010200800400ULL, 0x8280010000800200ULL, 0x5980002100004080ULL,
0x2008800c81400121ULL, 0x8000808040002000ULL, 0x0084802000841000ULL, 0x0012001046000820ULL,
0x0023002431000800ULL, 0x0044010860040050ULL, 0x0085000100040200ULL, 0x001c800041001080ULL,
0x0120008080004000ULL, 0x2c00808020004000ULL, 0x0800820012260140ULL, 0x1010010010090021ULL,
0x4202020008041020ULL, 0xa800808004000200ULL, 0x0000040038011210ULL, 0x2001020004008041ULL,
0x0001400480048122ULL, 0x0000200080400080ULL, 0x0140124500200300ULL, 0x2410004040080401ULL,
0xc920040080800800ULL, 0x00c0040080800200ULL, 0x0405002100520004ULL, 0x0002010600048044ULL,
0x0010e14000800882ULL, 0x0010002000400058ULL, 0x02168a1000802000ULL, 0x1301001003002048ULL,
0x0808000a80800400ULL, 0x0082000400808002ULL, 0x0405280214005001ULL, 0x0302008402000041ULL,
0x0000800040008020ULL, 0x0480500020004000ULL, 0x1409001020010043ULL, 0x0000104200220008ULL,
0x52020120040a0010ULL, 0x0200020004008080ULL, 0x0408020001008080ULL, 0x02802a81114a000cULL,
0x08512b0080024100ULL, 0x2040910020400100ULL, 0x0203806001d00480ULL, 0x020900e0d0000900ULL,
0x0028080080040080ULL, 0x8000020080040080ULL, 0x1040100108020400ULL, 0x80d1210400844600ULL,
0x0047012013800445ULL, 0x0020802040001101ULL, 0x0020001100244009ULL, 0x80004500a1100009ULL,
0x0402002010840882ULL, 0xe052004804013082ULL, 0x00020c8810021b0cULL, 0x1000030144241082ULL,
};
static const U64 BISHOP_MAGICS[64] = {
0x000c9004ca040040ULL, 0x1008024082020028ULL, 0x0010010204240401ULL, 0x4014240080808584ULL,
0x0011104000040054ULL, 0x058c2208c0011000ULL, 0x1080845008040600ULL, 0x0000202210042009ULL,
0xc0c01320020c8200ULL, 0x0201024801010201ULL, 0x0004041800851908ULL, 0x4000040408900000ULL,
0x0010011040400000ULL, 0x3271011002112a88ULL, 0x2510341104422004ULL, 0x0000010042422054ULL,
0x04222004200c0510ULL, 0x0224800234180210ULL, 0x4042020404001200ULL, 0x0008048082004000ULL,
0x0104005610220000ULL, 0x0800808440504000ULL, 0x02060144020a1260ULL, 0x0001011080484204ULL,
0x5184464020200400ULL, 0x1004200502028404ULL, 0x4844900008002122ULL, 0x4020080001004008ULL,
0x1000840088802000ULL, 0x0010008101105004ULL, 0x0200810000880800ULL, 0x1b25090832004100ULL,
0x4202a02000042880ULL, 0x0010d42051100200ULL, 0x4000108209100400ULL, 0x2100400820420200ULL,
0x4008022400084100ULL, 0x2022308200410800ULL, 0x409682a200440600ULL, 0x010c010a40202404ULL,
0x1021440220104013ULL, 0x01088808020148c0ULL, 0x400050c028141000ULL, 0x0460004208020080ULL,
0x00902010a4010080ULL, 0x6001101000808042ULL, 0x1002100441001098ULL, 0x882400808108020cULL,
0x40010c0121080499ULL, 0xe006808808420000ULL, 0x8000302108088402ULL, 0x0000280084040890ULL,
0x4000110810340204ULL, 0xc406900250010404ULL, 0x1040c20882008000ULL, 0x4183080800808800ULL,
0x200903080a014400ULL, 0x8000020080841084ULL, 0x0402220100824102ULL, 0x010000010820a808ULL,
0x0002240808102410ULL, 0x020001c090960480ULL, 0xa00060a001820086ULL, 0x0122100906028a08ULL,
};

struct Magic {
    U64 mask;
    U64 magic;
    U64* att;
    int shift;
};
static Magic rookMg[64], bishopMg[64];
static U64 rookTable[102400], bishopTable[5248];

static inline U64 bishopAtt(int s, U64 occ) {
    const Magic& m = bishopMg[s];
    return m.att[((occ & m.mask) * m.magic) >> m.shift];
}
static inline U64 rookAtt(int s, U64 occ) {
    const Magic& m = rookMg[s];
    return m.att[((occ & m.mask) * m.magic) >> m.shift];
}

static U64 relevantMask(int sq, bool bishop) {
    U64 m = 0;
    for (int d = bishop ? 1 : 0; d < 8; d += 2) {
        U64 ray = rayTab[d][sq];
        if (!ray) continue;
        int edge = (d <= 2 || d == 7) ? msb(ray) : lsb(ray);  // outermost square of the ray
        m |= ray & ~bit(edge);
    }
    return m;
}

static void initMagics() {
    U64* rp = rookTable;
    U64* bp = bishopTable;
    for (int sq = 0; sq < 64; sq++) {
        for (int bishop = 0; bishop < 2; bishop++) {
            Magic& mg = bishop ? bishopMg[sq] : rookMg[sq];
            mg.mask = relevantMask(sq, bishop != 0);
            mg.magic = bishop ? BISHOP_MAGICS[sq] : ROOK_MAGICS[sq];
            int bits = popcnt(mg.mask);
            mg.shift = 64 - bits;
            U64*& ptr = bishop ? bp : rp;
            mg.att = ptr;
            ptr += (1ULL << bits);
            U64 occ = 0;
            do {
                int idx = (int)((occ * mg.magic) >> mg.shift);
                mg.att[idx] = bishop ? bishopAttSlow(sq, occ) : rookAttSlow(sq, occ);
                occ = (occ - mg.mask) & mg.mask;
            } while (occ);
        }
    }
}

// ----------------------------------------------------------------------------
//  Position
// ----------------------------------------------------------------------------
struct Position {
    U64 bb[12];       // piece bitboards, index = color * 6 + type
    U64 occ[2];       // occupancy per color
    int8_t board[64]; // piece on each square or NO_PIECE
    int side;
    int castle;
    int ep;           // en-passant target square or -1 (only set if a capture is possible)
    int halfmove;
    int fullmove;
    U64 key;
};

// Pawn-only Zobrist key: identical pawn structures share correction knowledge.
static inline U64 pawnStructureKey(const Position& p) {
    U64 key = 0;
    for (int color = 0; color < 2; color++) {
        U64 pawns = p.bb[color * 6 + PAWN];
        while (pawns) key ^= zPawn[color][popLsb(pawns)];
    }
    if (p.side == BLACK) key ^= zSide;  // correction values are side-to-move relative
    return key;
}

// Non-pawn placement key, also relative to the side to move.
static inline U64 piecePlacementKey(const Position& p) {
    U64 key = 0;
    for (int pc = 0; pc < 12; pc++) {
        if (pc % 6 == PAWN) continue;
        U64 pieces = p.bb[pc];
        while (pieces) key ^= zPiece[pc][popLsb(pieces)];
    }
    if (p.side == BLACK) key ^= zSide;
    return key;
}

static inline U64 occAll(const Position& p) { return p.occ[0] | p.occ[1]; }
// The fifty-move clock changes search outcomes, so TT entries must distinguish it.
static inline U64 transpositionKey(const Position& p) { return p.key ^ zRule50[std::min(p.halfmove, 100)]; }
static inline int kingSq(const Position& p, int c) { return lsb(p.bb[c * 6 + KING]); }

static bool syzygyWdlToScore(unsigned wdl, int ply, int& score) {
    switch (wdl) {
        case TB_WIN:
            score = SYZYGY_WIN_SCORE - ply;
            return true;
        case TB_LOSS:
            score = -SYZYGY_WIN_SCORE + ply;
            return true;
        // Cursed wins and blessed losses are draws under the fifty-move rule.
        case TB_CURSED_WIN:
        case TB_BLESSED_LOSS:
        case TB_DRAW:
            score = 0;
            return true;
        default:
            return false;
    }
}

static bool syzygyProbeWdl(const Position& p, int ply, int& score) {
    if (!syzygyReady.load(std::memory_order_acquire) || p.castle != 0 || p.halfmove != 0)
        return false;

    const unsigned pieces = (unsigned)popcnt(occAll(p));
    if (pieces > TB_LARGEST || pieces < 2)
        return false;

    const unsigned wdl = tb_probe_wdl(
        p.occ[WHITE], p.occ[BLACK],
        p.bb[KING] | p.bb[6 + KING],
        p.bb[QUEEN] | p.bb[6 + QUEEN],
        p.bb[ROOK] | p.bb[6 + ROOK],
        p.bb[BISHOP] | p.bb[6 + BISHOP],
        p.bb[KNIGHT] | p.bb[6 + KNIGHT],
        p.bb[PAWN] | p.bb[6 + PAWN],
        0, 0, p.ep < 0 ? 0u : (unsigned)p.ep, p.side == WHITE
    );
    return syzygyWdlToScore(wdl, ply, score);
}

static inline void putPiece(Position& p, int pc, int sq) {
    U64 b = bit(sq);
    p.bb[pc] |= b;
    p.occ[pc >= 6] |= b;
    p.board[sq] = (int8_t)pc;
    p.key ^= zPiece[pc][sq];
}
static inline void removePiece(Position& p, int sq) {
    int pc = p.board[sq];
    U64 b = bit(sq);
    p.bb[pc] &= ~b;
    p.occ[pc >= 6] &= ~b;
    p.board[sq] = NO_PIECE;
    p.key ^= zPiece[pc][sq];
}
static inline void movePiece(Position& p, int from, int to) {
    int pc = p.board[from];
    U64 m = bit(from) | bit(to);
    p.bb[pc] ^= m;
    p.occ[pc >= 6] ^= m;
    p.board[from] = NO_PIECE;
    p.board[to] = (int8_t)pc;
    p.key ^= zPiece[pc][from] ^ zPiece[pc][to];
}

static U64 computeKey(const Position& p) {
    U64 k = 0;
    for (int s = 0; s < 64; s++)
        if (p.board[s] != NO_PIECE) k ^= zPiece[p.board[s]][s];
    k ^= zCastle[p.castle];
    if (p.ep != -1) k ^= zEp[p.ep & 7];
    if (p.side == BLACK) k ^= zSide;
    return k;
}

static inline bool attackedBy(const Position& p, int sq, int by, U64 occ);

static bool setFen(Position& p, const std::string& fen) {
    // Parse transactionally: invalid input must never partially overwrite a live position.
    Position next{};
    for (int i = 0; i < 64; i++) next.board[i] = NO_PIECE;

    std::istringstream is(fen);
    std::string placement, side, castling, ep, hmText, fmText, extra;
    if (!(is >> placement >> side >> castling >> ep)) return false;
    if (side != "w" && side != "b") return false;

    int hm = 0, fm = 1;
    if (is >> hmText) {
        if (!(is >> fmText)) return false;
        auto parseCounter = [](const std::string& token, int& value) {
            if (token.empty()) return false;
            long long n = 0;
            for (unsigned char ch : token) {
                if (ch < '0' || ch > '9') return false;
                int digit = ch - '0';
                if (n > (2147483647LL - digit) / 10) return false;
                n = n * 10 + digit;
            }
            value = (int)n;
            return true;
        };
        if (!parseCounter(hmText, hm) || !parseCounter(fmText, fm) || fm < 1) return false;
    }
    if (is >> extra) return false;

    int r = 7, f = 0, ranks = 1;
    const char* pcs = "PNBRQKpnbrqk";
    for (char ch : placement) {
        if (ch == '/') {
            if (f != 8 || r == 0) return false;
            --r; ++ranks; f = 0;
        } else if (ch >= '1' && ch <= '8') {
            int empty = ch - '0';
            if (f + empty > 8) return false;
            f += empty;
        } else {
            const char* q = std::strchr(pcs, ch);
            if (!q || f >= 8) return false;
            putPiece(next, (int)(q - pcs), r * 8 + f);
            ++f;
        }
    }
    if (ranks != 8 || r != 0 || f != 8) return false;
    if (popcnt(next.bb[KING]) != 1 || popcnt(next.bb[6 + KING]) != 1) return false;
    if ((next.bb[PAWN] | next.bb[6 + PAWN]) & 0xFF000000000000FFULL) return false;
    if (popcnt(next.bb[PAWN]) > 8 || popcnt(next.bb[6 + PAWN]) > 8) return false;

    next.side = side == "b" ? BLACK : WHITE;
    bool seen[4] = {false, false, false, false};
    if (castling != "-") {
        for (char ch : castling) {
            int index = -1, flag = 0;
            switch (ch) {
                case 'K': index = 0; flag = CR_WK; break;
                case 'Q': index = 1; flag = CR_WQ; break;
                case 'k': index = 2; flag = CR_BK; break;
                case 'q': index = 3; flag = CR_BQ; break;
                default: return false;
            }
            if (seen[index]) return false;
            seen[index] = true;
            next.castle |= flag;
        }
    }

    if ((next.castle & CR_WK) && !(next.board[4] == KING && next.board[7] == ROOK)) next.castle &= ~CR_WK;
    if ((next.castle & CR_WQ) && !(next.board[4] == KING && next.board[0] == ROOK)) next.castle &= ~CR_WQ;
    if ((next.castle & CR_BK) && !(next.board[60] == 6 + KING && next.board[63] == 6 + ROOK)) next.castle &= ~CR_BK;
    if ((next.castle & CR_BQ) && !(next.board[60] == 6 + KING && next.board[56] == 6 + ROOK)) next.castle &= ~CR_BQ;

    next.ep = -1;
    if (ep != "-") {
        if (ep.size() != 2 || ep[0] < 'a' || ep[0] > 'h' || ep[1] < '1' || ep[1] > '8') return false;
        int sq = (ep[1] - '1') * 8 + (ep[0] - 'a');
        int pusher = next.side ^ 1;
        bool rankOk = next.side == WHITE ? (sq >> 3) == 5 : (sq >> 3) == 2;
        int pushed = next.side == WHITE ? sq - 8 : sq + 8;
        if (!rankOk || next.board[sq] != NO_PIECE || next.board[pushed] != pusher * 6 + PAWN) return false;
        if (pawnAtt[pusher][sq] & next.bb[next.side * 6 + PAWN]) next.ep = sq;
    }

    next.halfmove = hm;
    next.fullmove = fm;
    next.key = computeKey(next);
    if (attackedBy(next, kingSq(next, next.side ^ 1), next.side, occAll(next))) return false;
    p = next;
    return true;
}
static std::string getFen(const Position& p) {
    std::string s;
    for (int r = 7; r >= 0; r--) {
        int empty = 0;
        for (int f = 0; f < 8; f++) {
            int pc = p.board[r * 8 + f];
            if (pc == NO_PIECE) {
                empty++;
                continue;
            }
            if (empty) {
                s += char('0' + empty);
                empty = 0;
            }
            s += "PNBRQKpnbrqk"[pc];
        }
        if (empty) s += char('0' + empty);
        if (r) s += '/';
    }
    s += p.side == WHITE ? " w " : " b ";
    if (!p.castle) {
        s += "-";
    } else {
        if (p.castle & CR_WK) s += 'K';
        if (p.castle & CR_WQ) s += 'Q';
        if (p.castle & CR_BK) s += 'k';
        if (p.castle & CR_BQ) s += 'q';
    }
    s += " ";
    if (p.ep == -1) {
        s += "-";
    } else {
        s += char('a' + (p.ep & 7));
        s += char('1' + (p.ep >> 3));
    }
    s += " " + std::to_string(p.halfmove) + " " + std::to_string(p.fullmove);
    return s;
}

static std::string moveToStr(Move m) {
    std::string s;
    int f = mFrom(m), t = mTo(m);
    s += char('a' + (f & 7));
    s += char('1' + (f >> 3));
    s += char('a' + (t & 7));
    s += char('1' + (t >> 3));
    if (mPromo(m)) s += "nbrq"[mPromo(m) - 1];
    return s;
}

// ----------------------------------------------------------------------------
//  Attacks, move generation, make move
// ----------------------------------------------------------------------------
static inline bool attackedBy(const Position& p, int sq, int by, U64 occ) {
    if (pawnAtt[by ^ 1][sq] & p.bb[by * 6 + PAWN]) return true;
    if (knightAtt[sq] & p.bb[by * 6 + KNIGHT]) return true;
    if (kingAtt[sq] & p.bb[by * 6 + KING]) return true;
    U64 bq = p.bb[by * 6 + BISHOP] | p.bb[by * 6 + QUEEN];
    if (bq && (bishopAtt(sq, occ) & bq)) return true;
    U64 rq = p.bb[by * 6 + ROOK] | p.bb[by * 6 + QUEEN];
    if (rq && (rookAtt(sq, occ) & rq)) return true;
    return false;
}
static inline bool isInCheck(const Position& p) { return attackedBy(p, kingSq(p, p.side), p.side ^ 1, occAll(p)); }

// Pseudo-legal move generation. capsOnly: captures + all promotions (for quiescence).
static void genMoves(const Position& p, MoveList& ml, bool capsOnly) {
    const int us = p.side, them = us ^ 1;
    const U64 all = occAll(p);
    const U64 enemy = p.occ[them], own = p.occ[us];

    U64 pawns = p.bb[us * 6 + PAWN];
    const int up = us == WHITE ? 8 : -8;
    const int promoRank = us == WHITE ? 6 : 1;
    const int startRank = us == WHITE ? 1 : 6;
    const int lowPromo = KNIGHT;
    while (pawns) {
        int from = popLsb(pawns);
        int r = from >> 3;
        int to = from + up;
        if (!(all & bit(to))) {
            if (r == promoRank) {
                for (int pr = QUEEN; pr >= lowPromo; pr--) ml.add(makeMoveCode(from, to, pr));
            } else if (!capsOnly) {
                ml.add(makeMoveCode(from, to));
                if (r == startRank && !(all & bit(to + up))) ml.add(makeMoveCode(from, to + up, 0, F_DOUBLE));
            }
        }
        U64 att = pawnAtt[us][from] & enemy;
        while (att) {
            int t = popLsb(att);
            if (r == promoRank) {
                for (int pr = QUEEN; pr >= lowPromo; pr--) ml.add(makeMoveCode(from, t, pr));
            } else {
                ml.add(makeMoveCode(from, t));
            }
        }
        if (p.ep != -1 && (pawnAtt[us][from] & bit(p.ep))) ml.add(makeMoveCode(from, p.ep, 0, F_EP));
    }

    for (int t = KNIGHT; t <= KING; t++) {
        U64 b = p.bb[us * 6 + t];
        while (b) {
            int from = popLsb(b);
            U64 att;
            switch (t) {
                case KNIGHT: att = knightAtt[from]; break;
                case BISHOP: att = bishopAtt(from, all); break;
                case ROOK: att = rookAtt(from, all); break;
                case QUEEN: att = bishopAtt(from, all) | rookAtt(from, all); break;
                default: att = kingAtt[from]; break;
            }
            att &= capsOnly ? enemy : ~own;
            while (att) ml.add(makeMoveCode(from, popLsb(att)));
        }
    }

    if (!capsOnly && p.castle) {
        if (us == WHITE) {
            if ((p.castle & CR_WK) && !(all & (bit(5) | bit(6))) && !attackedBy(p, 4, them, all) &&
                !attackedBy(p, 5, them, all) && !attackedBy(p, 6, them, all))
                ml.add(makeMoveCode(4, 6, 0, F_CASTLE));
            if ((p.castle & CR_WQ) && !(all & (bit(1) | bit(2) | bit(3))) && !attackedBy(p, 4, them, all) &&
                !attackedBy(p, 3, them, all) && !attackedBy(p, 2, them, all))
                ml.add(makeMoveCode(4, 2, 0, F_CASTLE));
        } else {
            if ((p.castle & CR_BK) && !(all & (bit(61) | bit(62))) && !attackedBy(p, 60, them, all) &&
                !attackedBy(p, 61, them, all) && !attackedBy(p, 62, them, all))
                ml.add(makeMoveCode(60, 62, 0, F_CASTLE));
            if ((p.castle & CR_BQ) && !(all & (bit(57) | bit(58) | bit(59))) && !attackedBy(p, 60, them, all) &&
                !attackedBy(p, 59, them, all) && !attackedBy(p, 58, them, all))
                ml.add(makeMoveCode(60, 58, 0, F_CASTLE));
        }
    }
}

// Undo data stores every non-reconstructible field plus the exact Zobrist key.
struct UndoState {
    int capturedPiece = NO_PIECE;
    int capturedSquare = -1;
    int oldCastle = 0;
    int oldEp = -1;
    int oldHalfmove = 0;
    int oldFullmove = 1;
    U64 oldKey = 0;
};

// Applies a pseudo-legal move. The caller must check legality afterwards
// (own king not attacked) with kingExposed().
static void doMove(Position& p, Move m, UndoState& undo) {
    // UndoState may be reused by callers; never let capture data leak into a later move.
    undo = UndoState{};
    undo.oldCastle = p.castle;
    undo.oldEp = p.ep;
    undo.oldHalfmove = p.halfmove;
    undo.oldFullmove = p.fullmove;
    undo.oldKey = p.key;
    const int us = p.side, them = us ^ 1;
    const int from = mFrom(m), to = mTo(m), promo = mPromo(m), flags = mFlags(m);
    const int pc = p.board[from];
    if (p.ep != -1) p.key ^= zEp[p.ep & 7];
    p.key ^= zCastle[p.castle];
    p.ep = -1;
    p.halfmove++;
    if (p.board[to] != NO_PIECE) {
        undo.capturedPiece = p.board[to];
        undo.capturedSquare = to;
        removePiece(p, to);
        p.halfmove = 0;
    }
    if (typeOf(pc) == PAWN) p.halfmove = 0;
    movePiece(p, from, to);
    if (flags & F_EP) {
        undo.capturedSquare = to + (us == WHITE ? -8 : 8);
        undo.capturedPiece = p.board[undo.capturedSquare];
        removePiece(p, undo.capturedSquare);
    }
    if (promo) {
        removePiece(p, to);
        putPiece(p, us * 6 + promo, to);
    }
    if (flags & F_CASTLE) {
        if (to == 6) movePiece(p, 7, 5);
        else if (to == 2) movePiece(p, 0, 3);
        else if (to == 62) movePiece(p, 63, 61);
        else if (to == 58) movePiece(p, 56, 59);
    }
    if (flags & F_DOUBLE) {
        int epSq = (from + to) / 2;
        if (pawnAtt[us][epSq] & p.bb[them * 6 + PAWN]) {
            p.ep = epSq;
            p.key ^= zEp[epSq & 7];
        }
    }
    p.castle &= castleMask[from] & castleMask[to];
    p.key ^= zCastle[p.castle];
    p.side = them;
    p.key ^= zSide;
    if (us == BLACK) p.fullmove++;
}

static void undoMove(Position& p, Move m, const UndoState& undo) {
    const int us = p.side ^ 1;
    const int from = mFrom(m), to = mTo(m), promo = mPromo(m), flags = mFlags(m);

    if (flags & F_CASTLE) {
        if (to == 6) movePiece(p, 5, 7);
        else if (to == 2) movePiece(p, 3, 0);
        else if (to == 62) movePiece(p, 61, 63);
        else if (to == 58) movePiece(p, 59, 56);
    }
    if (promo) {
        removePiece(p, to);
        putPiece(p, us * 6 + PAWN, from);
    } else {
        movePiece(p, to, from);
    }
    if (undo.capturedPiece != NO_PIECE)
        putPiece(p, undo.capturedPiece, undo.capturedSquare);

    p.side = us;
    p.castle = undo.oldCastle;
    p.ep = undo.oldEp;
    p.halfmove = undo.oldHalfmove;
    p.fullmove = undo.oldFullmove;
    p.key = undo.oldKey;
}

struct ScopedMove {
    Position& pos;
    Move move;
    UndoState undo;
    ScopedMove(Position& p, Move m) : pos(p), move(m) { doMove(pos, move, undo); }
    ~ScopedMove() { undoMove(pos, move, undo); }
    ScopedMove(const ScopedMove&) = delete;
    ScopedMove& operator=(const ScopedMove&) = delete;
};

// Compatibility helper for replay/setup paths that do not need a later undo.
static void makeMove(Position& p, Move m) {
    UndoState ignored;
    doMove(p, m, ignored);
}

static inline bool kingExposed(const Position& p, int mover) {
    return attackedBy(p, kingSq(p, mover), mover ^ 1, occAll(p));
}

static void makeNull(Position& p) {
    if (p.ep != -1) {
        p.key ^= zEp[p.ep & 7];
        p.ep = -1;
    }
    p.side ^= 1;
    p.key ^= zSide;
    // Null moves are search artifacts, not real moves: do not advance the fifty-move clock.
}

static void genLegal(Position& p, MoveList& out) {
    MoveList ml;
    genMoves(p, ml, false);
    const int mover = p.side;
    for (int i = 0; i < ml.count; i++) {
        ScopedMove made(p, ml.moves[i]);
        if (!kingExposed(p, mover)) out.add(ml.moves[i]);
    }
}

static bool hasLegalMove(Position& p) {
    MoveList ml;
    genMoves(p, ml, false);
    const int mover = p.side;
    for (int i = 0; i < ml.count; i++) {
        ScopedMove made(p, ml.moves[i]);
        if (!kingExposed(p, mover)) return true;
    }
    return false;
}

static Move parseMove(Position& p, const std::string& str) {
    MoveList ml;
    genLegal(p, ml);
    for (int i = 0; i < ml.count; i++)
        if (moveToStr(ml.moves[i]) == str) return ml.moves[i];
    return 0;
}

// ----------------------------------------------------------------------------
//  Perft
// ----------------------------------------------------------------------------
static U64 perft(Position& p, int depth) {
    MoveList ml;
    genMoves(p, ml, false);
    U64 n = 0;
    const int mover = p.side;
    for (int i = 0; i < ml.count; i++) {
        ScopedMove made(p, ml.moves[i]);
        if (kingExposed(p, mover)) continue;
        n += depth == 1 ? 1 : perft(p, depth - 1);
    }
    return n;
}

struct PerftCase {
    const char* fen;
    int depth;
    U64 nodes;
};
static const PerftCase PERFT_CASES[] = {
    {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 5, 4865609ULL},
    {"r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 4, 4085603ULL},
    {"8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 5, 674624ULL},
    {"r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 4, 422333ULL},
    {"rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 4, 2103487ULL},
    {"r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10", 4, 3894594ULL},
};

static bool fenParserSuite() {
    struct Case { const char* name; const char* fen; bool valid; };
    static const Case cases[] = {
        {"start position", START_FEN, true},
        {"four-field FEN", "4k3/8/8/8/8/8/8/4K3 w - -", true},
        {"capturable en-passant", "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2", true},
        {"uncapturable en-passant target", "4k3/8/8/3p4/8/8/8/4K3 w - d6 0 2", true},
        {"short rank", "7/8/8/8/8/8/8/4K2k w - - 0 1", false},
        {"overfull rank", "88/8/8/8/8/8/8/4K2k w - - 0 1", false},
        {"invalid placement character", "4k3/8/8/8/8/8/8/4K2x w - - 0 1", false},
        {"seven ranks", "8/8/8/8/8/8/4K2k w - - 0 1", false},
        {"invalid active color", "4k3/8/8/8/8/8/8/4K3 x - - 0 1", false},
        {"unknown castling flag", "4k3/8/8/8/8/8/8/4K3 w Kx - 0 1", false},
        {"duplicate castling flag", "4k3/8/8/8/8/8/8/4K3 w KK - 0 1", false},
        {"bad en-passant square", "4k3/8/8/8/8/8/8/4K3 w - z9 0 1", false},
        {"missing double-stepped pawn", "4k3/8/8/8/8/8/8/4K3 w - d6 0 2", false},
        {"negative halfmove clock", "4k3/8/8/8/8/8/8/4K3 w - - -1 1", false},
        {"zero fullmove number", "4k3/8/8/8/8/8/8/4K3 w - - 0 0", false},
        {"extra FEN token", "4k3/8/8/8/8/8/8/4K3 w - - 0 1 extra", false},
        {"missing king", "8/8/8/8/8/8/8/8 w - - 0 1", false}
    };
    bool ok = true;
    for (const Case& c : cases) {
        Position test{};
        bool accepted = setFen(test, c.fen);
        bool good = accepted == c.valid;
        ok &= good;
        std::printf("%s FEN: %s\\n", good ? "OK  " : "FAIL", c.name);
    }
    Position preserved{};
    setFen(preserved, START_FEN);
    std::string before = getFen(preserved);
    bool unchanged = !setFen(preserved, cases[9].fen) && getFen(preserved) == before;
    ok &= unchanged;
    std::printf("%s rejected FEN preserves position\\n", unchanged ? "OK  " : "FAIL");
    return ok;
}

static bool samePosition(const Position& a, const Position& b) {
    for (int i = 0; i < 12; ++i) if (a.bb[i] != b.bb[i]) return false;
    for (int i = 0; i < 2; ++i) if (a.occ[i] != b.occ[i]) return false;
    for (int i = 0; i < 64; ++i) if (a.board[i] != b.board[i]) return false;
    return a.side == b.side && a.castle == b.castle && a.ep == b.ep &&
           a.halfmove == b.halfmove && a.fullmove == b.fullmove && a.key == b.key;
}

static bool perftSuite() {
    bool ok = fenParserSuite();
    {   // magic lookups must agree with the slow ray method
        U64 x = 88172645463325252ULL;
        bool magicOk = true;
        for (int i = 0; i < 200000 && magicOk; i++) {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            U64 occ = x & (x >> 3 ^ x << 5);
            int sq = (int)((x >> 20) & 63);
            if (rookAtt(sq, occ) != rookAttSlow(sq, occ) || bishopAtt(sq, occ) != bishopAttSlow(sq, occ)) magicOk = false;
        }
        std::printf(magicOk ? "OK   magic bitboards match the ray method\n" : "FAIL magic bitboards\n");
        ok &= magicOk;
    }
    {
        Position promotionPos;
        const bool parsed = setFen(promotionPos, "7k/P7/8/8/8/8/8/7K w - - 0 1");
        MoveList tacticalMoves;
        if (parsed) genMoves(promotionPos, tacticalMoves, true);
        int promotionMask = 0, promotionCount = 0;
        for (int i = 0; i < tacticalMoves.count; i++) {
            const int promo = mPromo(tacticalMoves.moves[i]);
            if (promo) {
                promotionMask |= 1 << promo;
                promotionCount++;
            }
        }
        const int expectedMask = (1 << KNIGHT) | (1 << BISHOP) | (1 << ROOK) | (1 << QUEEN);
        const bool good = parsed && promotionCount == 4 && promotionMask == expectedMask;
        ok &= good;
        std::printf("%s all four promotions in quiescence move generation\n", good ? "OK  " : "FAIL");
    }
    {
        Position nullPos;
        const bool parsed = setFen(nullPos, "7k/8/8/8/8/8/8/K7 w - - 99 1");
        const int before = parsed ? nullPos.halfmove : -1;
        if (parsed) makeNull(nullPos);
        const bool good = parsed && nullPos.halfmove == before;
        ok &= good;
        std::printf("%s null move preserves fifty-move clock\n", good ? "OK  " : "FAIL");
    }
    {
        // Exercise every generated move type and require an exact state round-trip.
        static const char* roundTripFens[] = {
            START_FEN,
            "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", // both castling sides
            "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2",   // en passant
            "7k/P7/8/8/8/8/8/7K w - - 0 1",        // promotions
            "4k3/8/8/3p4/4P3/8/8/4K3 w - - 7 9"    // capture and clocks
        };
        bool roundTripOk = true;
        int testedMoves = 0;
        for (const char* fen : roundTripFens) {
            Position test;
            if (!setFen(test, fen)) { roundTripOk = false; break; }
            const Position original = test;
            MoveList moves;
            genMoves(test, moves, false);
            for (int i = 0; i < moves.count; ++i) {
                UndoState undo;
                doMove(test, moves.moves[i], undo);
                undoMove(test, moves.moves[i], undo);
                ++testedMoves;
                if (!samePosition(test, original)) { roundTripOk = false; break; }
            }
            if (!roundTripOk) break;
        }
        ok &= roundTripOk;
        std::printf("%s Make/Undo exact round-trip (%d moves across special-move positions)\\n",
                    roundTripOk ? "OK  " : "FAIL", testedMoves);
    }
    {
        // Regression: reusing one UndoState after a capture must not replay stale capture data.
        Position capturePos, quietPos;
        const bool parsed = setFen(capturePos, "4k3/8/8/3p4/4P3/8/8/4K3 w - - 0 1") &&
                            setFen(quietPos, START_FEN);
        const Position captureOriginal = capturePos;
        const Position quietOriginal = quietPos;
        const Move capture = parsed ? parseMove(capturePos, "e4d5") : 0;
        const Move quiet = parsed ? parseMove(quietPos, "e2e4") : 0;
        UndoState reused;
        bool reuseOk = parsed && capture && quiet;
        if (reuseOk) {
            doMove(capturePos, capture, reused);
            undoMove(capturePos, capture, reused);
            doMove(quietPos, quiet, reused);
            undoMove(quietPos, quiet, reused);
            reuseOk = samePosition(capturePos, captureOriginal) &&
                      samePosition(quietPos, quietOriginal);
        }
        ok &= reuseOk;
        std::printf("%s reused UndoState clears stale capture data\\n", reuseOk ? "OK  " : "FAIL");
    }
    {
        // Nested deterministic random playouts exercise long Make/Undo stacks.
        auto consistent = [](const Position& p) {
            U64 bb[12] = {}, occ[2] = {};
            for (int sq = 0; sq < 64; ++sq) {
                const int pc = p.board[sq];
                if (pc == NO_PIECE) continue;
                if (pc < 0 || pc >= 12) return false;
                bb[pc] |= bit(sq);
                occ[pc / 6] |= bit(sq);
            }
            for (int pc = 0; pc < 12; ++pc) if (bb[pc] != p.bb[pc]) return false;
            for (int c = 0; c < 2; ++c) if (occ[c] != p.occ[c]) return false;
            return p.key == computeKey(p);
        };
        U64 randomState = 0xD1B54A32D192ED03ULL;
        auto nextRandom = [&]() {
            randomState ^= randomState >> 12;
            randomState ^= randomState << 25;
            randomState ^= randomState >> 27;
            return randomState * 0x2545F4914F6CDD1DULL;
        };
        bool stressOk = true;
        int testedPlies = 0;
        for (int trial = 0; trial < 32 && stressOk; ++trial) {
            Position p;
            if (!setFen(p, START_FEN)) { stressOk = false; break; }
            const Position original = p;
            Move moves[96];
            UndoState undos[96];
            int plies = 0;
            while (plies < 96) {
                MoveList legal;
                genLegal(p, legal);
                if (!legal.count) break;
                const Move m = legal.moves[nextRandom() % legal.count];
                moves[plies] = m;
                doMove(p, m, undos[plies]);
                ++plies;
                ++testedPlies;
                if (!consistent(p)) { stressOk = false; break; }
            }
            while (plies > 0) {
                --plies;
                undoMove(p, moves[plies], undos[plies]);
                if (!consistent(p)) stressOk = false;
            }
            if (!samePosition(p, original)) stressOk = false;
        }
        ok &= stressOk;
        std::printf("%s nested random Make/Undo stress (%d plies)\\n",
                    stressOk ? "OK  " : "FAIL", testedPlies);
    }
    for (const PerftCase& c : PERFT_CASES) {
        Position p;
        setFen(p, c.fen);
        U64 n = perft(p, c.depth);
        bool good = n == c.nodes;
        ok &= good;
        std::printf("%s depth %d: %llu (expected %llu) %s\n", good ? "OK  " : "FAIL", c.depth, (unsigned long long)n,
                    (unsigned long long)c.nodes, c.fen);
    }
    std::printf(ok ? "perft suite: ALL PASSED\n" : "perft suite: FAILED\n");
    std::fflush(stdout);
    return ok;
}

// ----------------------------------------------------------------------------
//  Evaluation (tapered material + piece-square tables)
// ----------------------------------------------------------------------------
// Tables are written from White's point of view, rank 8 first.
static const int MAT[6] = {100, 320, 330, 500, 900, 0};
static const int PHASE[6] = {0, 1, 1, 2, 4, 0};
static const int PST[5][64] = {
    {// pawn
     0, 0, 0, 0, 0, 0, 0, 0, 50, 50, 50, 50, 50, 50, 50, 50, 10, 10, 20, 30, 30, 20, 10, 10, 5, 5, 10, 25, 25, 10, 5, 5,
     0, 0, 0, 20, 20, 0, 0, 0, 5, -5, -10, 0, 0, -10, -5, 5, 5, 10, 10, -20, -20, 10, 10, 5, 0, 0, 0, 0, 0, 0, 0, 0},
    {// knight
     -50, -40, -30, -30, -30, -30, -40, -50, -40, -20, 0, 0, 0, 0, -20, -40, -30, 0, 10, 15, 15, 10, 0, -30, -30, 5, 15,
     20, 20, 15, 5, -30, -30, 0, 15, 20, 20, 15, 0, -30, -30, 5, 10, 15, 15, 10, 5, -30, -40, -20, 0, 5, 5, 0, -20, -40,
     -50, -40, -30, -30, -30, -30, -40, -50},
    {// bishop
     -20, -10, -10, -10, -10, -10, -10, -20, -10, 0, 0, 0, 0, 0, 0, -10, -10, 0, 5, 10, 10, 5, 0, -10, -10, 5, 5, 10, 10,
     5, 5, -10, -10, 0, 10, 10, 10, 10, 0, -10, -10, 10, 10, 10, 10, 10, 10, -10, -10, 5, 0, 0, 0, 0, 5, -10, -20, -10,
     -10, -10, -10, -10, -10, -20},
    {// rook
     0, 0, 0, 0, 0, 0, 0, 0, 5, 10, 10, 10, 10, 10, 10, 5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0,
     0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, 0, 0, 0, 5, 5, 0, 0, 0},
    {// queen
     -20, -10, -10, -5, -5, -10, -10, -20, -10, 0, 0, 0, 0, 0, 0, -10, -10, 0, 5, 5, 5, 5, 0, -10, -5, 0, 5, 5, 5, 5, 0,
     -5, 0, 0, 5, 5, 5, 5, 0, -5, -10, 5, 5, 5, 5, 5, 0, -10, -10, 0, 5, 0, 0, 0, 0, -10, -20, -10, -10, -5, -5, -10,
     -10, -20}};
static const int KING_MG[64] = {-30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30,
                                -30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30,
                                -20, -30, -30, -40, -40, -30, -30, -20, -10, -20, -20, -20, -20, -20, -20, -10,
                                20,  20,  0,   0,   0,   0,   20,  20,  20,  30,  10,  0,   0,   10,  30,  20};
static const int KING_EG[64] = {-50, -40, -30, -20, -20, -30, -40, -50, -30, -20, -10, 0,   0,   -10, -20, -30,
                                -30, -10, 20,  30,  30,  20,  -10, -30, -30, -10, 30,  40,  40,  30,  -10, -30,
                                -30, -10, 30,  40,  40,  30,  -10, -30, -30, -10, 20,  30,  30,  20,  -10, -30,
                                -30, -30, 0,   0,   0,   0,   -30, -30, -50, -30, -30, -30, -30, -30, -30, -50};

// ---- Extra evaluation tables (built at startup) ----
static const U64 FILE_A_BB = 0x0101010101010101ULL, FILE_H_BB = 0x8080808080808080ULL;
static const U64 LIGHT_SQ = 0x55AA55AA55AA55AAULL;
static U64 FILE_BB[8], ADJ_FILES_BB[8], PASSED_BB[2][64], SPAN_BB[2][64], KING_ZONE_BB[2][64];
static int DIST[64][64];

static void initEvalTables() {
    for (int f = 0; f < 8; f++) FILE_BB[f] = FILE_A_BB << f;
    for (int f = 0; f < 8; f++) ADJ_FILES_BB[f] = (f > 0 ? FILE_BB[f - 1] : 0) | (f < 7 ? FILE_BB[f + 1] : 0);
    for (int s = 0; s < 64; s++) {
        int r = s >> 3, f = s & 7;
        U64 ahead[2] = {0, 0};
        for (int rr = r + 1; rr < 8; rr++) ahead[WHITE] |= 0xFFULL << (rr * 8);
        for (int rr = r - 1; rr >= 0; rr--) ahead[BLACK] |= 0xFFULL << (rr * 8);
        for (int c = 0; c < 2; c++) {
            SPAN_BB[c][s] = ADJ_FILES_BB[f] & ahead[c];
            PASSED_BB[c][s] = (FILE_BB[f] | ADJ_FILES_BB[f]) & ahead[c];
            U64 ring = kingAtt[s] | bit(s);
            KING_ZONE_BB[c][s] = ring | (c == WHITE ? ring << 8 : ring >> 8);
        }
        for (int t = 0; t < 64; t++) DIST[s][t] = std::max(std::abs(r - (t >> 3)), std::abs(f - (t & 7)));
    }
}

static inline U64 wpAttacks(U64 p) { return ((p << 7) & ~FILE_H_BB) | ((p << 9) & ~FILE_A_BB); }
static inline U64 bpAttacks(U64 p) { return ((p >> 7) & ~FILE_A_BB) | ((p >> 9) & ~FILE_H_BB); }
static inline int centerDist(int sq) { return std::max(std::abs(2 * (sq & 7) - 7), std::abs(2 * (sq >> 3) - 7)) / 2; }

static const int MOB_BASE[4] = {4, 6, 7, 13};  // knight, bishop, rook, queen
static const int MOB_MG[4] = {4, 5, 2, 1};
static const int MOB_EG[4] = {4, 5, 4, 2};
static const int ATK_WEIGHT[4] = {2, 2, 3, 5};
static const int PASSED_MG[8] = {0, 4, 8, 16, 32, 64, 96, 0};
static const int PASSED_EG[8] = {0, 8, 16, 32, 64, 120, 180, 0};

// Endgames that are theoretical draws although one side has material: the defender has a bare king.
// Every rule below was checked against an independent exhaustive retrograde analysis (see tests).
static bool knownDraw(const Position& p) {
    for (int a = 0; a < 2; a++) {  // a = attacking colour
        const int d = a ^ 1;
        if (p.occ[d] != p.bb[d * 6 + KING]) continue;
        const U64 knights = p.bb[a * 6 + KNIGHT], bishops = p.bb[a * 6 + BISHOP], pawns = p.bb[a * 6 + PAWN];
        if (p.bb[a * 6 + ROOK] | p.bb[a * 6 + QUEEN]) continue;
        if (!pawns) {
            if (!bishops && popcnt(knights) == 2) return true;  // K+N+N vs K
            if (!knights && popcnt(bishops) == 2 && ((bishops & LIGHT_SQ) == 0 || (bishops & ~LIGHT_SQ) == 0))
                return true;  // K+B+B vs K, both bishops on the same colour
        } else if (!knights && popcnt(bishops) == 1 && popcnt(pawns) == 1) {
            const int f = lsb(pawns) & 7;  // K+B+P vs K with a rook pawn and the wrong-coloured bishop
            if (f != 0 && f != 7) continue;
            const int corner = a == WHITE ? 56 + f : f;  // promotion square
            const bool bishopLight = (bishops & LIGHT_SQ) != 0, cornerLight = ((LIGHT_SQ >> corner) & 1) != 0;
            if (bishopLight != cornerLight && DIST[kingSq(p, d)][corner] <= 1) return true;
        }
    }
    return false;
}


namespace kpk {
enum { UNKNOWN = 0, DRAW = 1, WIN = 2, INVALID = 3 };
static constexpr int STATE_COUNT = 24 * 64 * 64 * 2;
static uint8_t table[STATE_COUNT];

static inline int index(int stm, int wk, int bk, int p) {
    const int pi = ((p >> 3) - 1) * 4 + (p & 7);
    return ((pi * 64 + wk) * 64 + bk) * 2 + stm;
}
static inline int pawnSquare(int pi) { return (pi / 4 + 1) * 8 + (pi % 4); }

static inline bool invalidState(int stm, int wk, int bk, int p) {
    return wk == bk || (kingAtt[wk] & bit(bk)) || wk == p || bk == p ||
           (stm == WHITE && (pawnAtt[WHITE][p] & bit(bk)));
}

// WDL is from the pawn side's point of view. UNKNOWN states are resolved to
// draws after the attractor reaches its fixed point.
static int classify(int stm, int wk, int bk, int p) {
    if (stm == WHITE) {
        bool anyWin = false, anyUnknown = false;

        U64 kingMoves = kingAtt[wk] & ~kingAtt[bk] & ~bit(p) & ~bit(bk);
        while (kingMoves) {
            const int to = popLsb(kingMoves);
            const int child = table[index(BLACK, to, bk, p)];
            if (child == WIN) anyWin = true;
            else if (child == UNKNOWN) anyUnknown = true;
        }

        const int to = p + 8;
        // The one-square advance must be clear before either push is legal.
        if (to < 64 && to != wk && to != bk) {
            if ((to >> 3) == 7) {
                // A promoted piece wins unless the bare king can capture it
                // immediately without moving onto a square defended by WK.
                if (!(kingAtt[bk] & bit(to)) || (kingAtt[wk] & bit(to)))
                    anyWin = true;
            } else {
                const int child = table[index(BLACK, wk, bk, to)];
                if (child == WIN) anyWin = true;
                else if (child == UNKNOWN) anyUnknown = true;

                if ((p >> 3) == 1) {
                    const int doubleTo = p + 16;
                    if (doubleTo != wk && doubleTo != bk) {
                        const int doubleChild = table[index(BLACK, wk, bk, doubleTo)];
                        if (doubleChild == WIN) anyWin = true;
                        else if (doubleChild == UNKNOWN) anyUnknown = true;
                    }
                }
            }
        }
        return anyWin ? WIN : (anyUnknown ? UNKNOWN : DRAW);
    }

    bool anyMove = false, anyDraw = false, anyUnknown = false;
    U64 kingMoves = kingAtt[bk] & ~kingAtt[wk] & ~pawnAtt[WHITE][p] & ~bit(wk);
    while (kingMoves) {
        const int to = popLsb(kingMoves);
        anyMove = true;
        if (to == p) {
            anyDraw = true; // capture the pawn: bare kings remain
            continue;
        }
        const int child = table[index(WHITE, wk, to, p)];
        if (child == DRAW) anyDraw = true;
        else if (child == UNKNOWN) anyUnknown = true;
    }
    if (!anyMove) return (pawnAtt[WHITE][p] & bit(bk)) ? WIN : DRAW;
    return anyDraw ? DRAW : (anyUnknown ? UNKNOWN : WIN);
}

static void init() {
    for (int pi = 0; pi < 24; ++pi) {
        const int p = pawnSquare(pi);
        for (int wk = 0; wk < 64; ++wk) {
            for (int bk = 0; bk < 64; ++bk) {
                for (int stm = 0; stm < 2; ++stm) {
                    table[index(stm, wk, bk, p)] =
                        invalidState(stm, wk, bk, p) ? INVALID : UNKNOWN;
                }
            }
        }
    }

    bool changed = true;
    while (changed) {
        changed = false;
        for (int pi = 0; pi < 24; ++pi) {
            const int p = pawnSquare(pi);
            for (int wk = 0; wk < 64; ++wk) {
                for (int bk = 0; bk < 64; ++bk) {
                    for (int stm = 0; stm < 2; ++stm) {
                        uint8_t& state = table[index(stm, wk, bk, p)];
                        if (state != UNKNOWN) continue;
                        const int result = classify(stm, wk, bk, p);
                        if (result != UNKNOWN) {
                            state = (uint8_t)result;
                            changed = true;
                        }
                    }
                }
            }
        }
    }

    // Remaining cyclic states are draws under infinite-play WDL semantics.
    for (int i = 0; i < STATE_COUNT; ++i)
        if (table[i] == UNKNOWN) table[i] = DRAW;
}

// Exhaustive closure check: every WDL label must agree with the legal
// successor choices of that state. This catches bad transitions and
// incomplete retrograde propagation, not merely table initialization.
static bool verify() {
    int valid = 0, wins = 0, draws = 0, invalid = 0, errors = 0;
    for (int pi = 0; pi < 24; ++pi) {
        const int p = pawnSquare(pi);
        for (int wk = 0; wk < 64; ++wk) {
            for (int bk = 0; bk < 64; ++bk) {
                for (int stm = 0; stm < 2; ++stm) {
                    const int actual = table[index(stm, wk, bk, p)];
                    if (invalidState(stm, wk, bk, p)) {
                        ++invalid;
                        if (actual != INVALID) ++errors;
                        continue;
                    }
                    ++valid;
                    if (actual == WIN) ++wins;
                    else if (actual == DRAW) ++draws;
                    else ++errors;

                    int expected = DRAW;
                    if (stm == WHITE) {
                        bool canWin = false;
                        U64 kingMoves = kingAtt[wk] & ~kingAtt[bk] & ~bit(p) & ~bit(bk);
                        while (kingMoves) {
                            const int to = popLsb(kingMoves);
                            if (table[index(BLACK, to, bk, p)] == WIN) canWin = true;
                        }

                        const int to = p + 8;
                        if (to < 64 && to != wk && to != bk) {
                            if ((to >> 3) == 7) {
                                if (!(kingAtt[bk] & bit(to)) || (kingAtt[wk] & bit(to)))
                                    canWin = true;
                            } else {
                                if (table[index(BLACK, wk, bk, to)] == WIN)
                                    canWin = true;
                                if ((p >> 3) == 1) {
                                    const int doubleTo = p + 16;
                                    if (doubleTo != wk && doubleTo != bk &&
                                        table[index(BLACK, wk, bk, doubleTo)] == WIN)
                                        canWin = true;
                                }
                            }
                        }
                        expected = canWin ? WIN : DRAW;
                    } else {
                        bool anyMove = false, allMovesLose = true;
                        U64 kingMoves = kingAtt[bk] & ~kingAtt[wk] & ~pawnAtt[WHITE][p] & ~bit(wk);
                        while (kingMoves) {
                            const int to = popLsb(kingMoves);
                            anyMove = true;
                            if (to == p || table[index(WHITE, wk, to, p)] != WIN)
                                allMovesLose = false;
                        }
                        if (!anyMove)
                            expected = (pawnAtt[WHITE][p] & bit(bk)) ? WIN : DRAW;
                        else
                            expected = allMovesLose ? WIN : DRAW;
                    }
                    if (actual != expected) ++errors;
                }
            }
        }
    }
    std::printf("%s KPK WDL closure: %d valid states (%d wins, %d draws), %d invalid, %d errors\n",
                errors == 0 ? "OK  " : "FAIL", valid, wins, draws, invalid, errors);
    return errors == 0;
}
} // namespace kpk

// KPK is a theoretical WDL table (50-move adjudication remains in search).
// KBNK is a directional heuristic: it drives the lone king toward a corner
// whose square colour matches the bishop; it is not a mate-distance table.
static bool specialEndgame(const Position& p, int& score) {
    const int pieces = popcnt(occAll(p));
    if (pieces == 3) {
        for (int strong = 0; strong < 2; ++strong) {
            const int weak = strong ^ 1;
            if (p.occ[weak] != p.bb[weak * 6 + KING]) continue;
            if (popcnt(p.bb[strong * 6 + PAWN]) != 1) continue;
            if (p.occ[strong] != (p.bb[strong * 6 + KING] | p.bb[strong * 6 + PAWN]))
                continue;

            int wk = kingSq(p, strong);
            int bk = kingSq(p, weak);
            int ps = lsb(p.bb[strong * 6 + PAWN]);
            int stm = p.side == strong ? WHITE : BLACK;

            if (strong == BLACK) {
                wk ^= 56;
                bk ^= 56;
                ps ^= 56;
            }
            if ((ps & 7) > 3) {
                wk ^= 7;
                bk ^= 7;
                ps ^= 7;
            }
            const int rank = ps >> 3;
            if (rank < 1 || rank > 6) return false;

            const int result = kpk::table[kpk::index(stm, wk, bk, ps)];
            if (result != kpk::WIN && result != kpk::DRAW) return false;
            const int value = result == kpk::WIN ? 500 + 40 * rank : 0;
            score = p.side == strong ? value : -value;
            return true;
        }
    }

    if (pieces == 4) {
        for (int strong = 0; strong < 2; ++strong) {
            const int weak = strong ^ 1;
            if (p.occ[weak] != p.bb[weak * 6 + KING]) continue;
            if (popcnt(p.bb[strong * 6 + BISHOP]) != 1 ||
                popcnt(p.bb[strong * 6 + KNIGHT]) != 1)
                continue;
            if (p.occ[strong] != (p.bb[strong * 6 + KING] |
                                  p.bb[strong * 6 + BISHOP] |
                                  p.bb[strong * 6 + KNIGHT]))
                continue;

            const int bishop = lsb(p.bb[strong * 6 + BISHOP]);
            const bool darkBishop = (((bishop >> 3) + (bishop & 7)) & 1) == 0;
            const int c1 = darkBishop ? 0 : 56;
            const int c2 = darkBishop ? 63 : 7;
            const int bk = kingSq(p, weak);
            const int wk = kingSq(p, strong);
            auto manhattan = [](int a, int b) {
                return std::abs((a >> 3) - (b >> 3)) + std::abs((a & 7) - (b & 7));
            };
            const int cornerDistance = std::min(manhattan(bk, c1), manhattan(bk, c2));
            const int kingDistance = manhattan(wk, bk);
            const int value = 700 + (7 - cornerDistance) * 50 + (14 - kingDistance) * 8;
            score = p.side == strong ? value : -value;
            return true;
        }
    }
    return false;
}


static inline U64 attackersTo(const Position& p, int sq, U64 occ);

static int rookBehindPassedPawnBonus(const Position& p, int color, int rookSq) {
    const U64 ownPawns = p.bb[color * 6 + PAWN];
    const U64 enemyPawns = p.bb[(color ^ 1) * 6 + PAWN];
    const int file = rookSq & 7;
    const int rookRank = color == WHITE ? (rookSq >> 3) : 7 - (rookSq >> 3);
    U64 sameFilePawns = ownPawns & FILE_BB[file];
    while (sameFilePawns) {
        const int pawnSq = popLsb(sameFilePawns);
        const int pawnRank = color == WHITE ? (pawnSq >> 3) : 7 - (pawnSq >> 3);
        if (pawnRank > rookRank && !(PASSED_BB[color][pawnSq] & enemyPawns))
            return 14;
    }
    return 0;
}

static int evaluate(const Position& p) {
    const U64 all = occAll(p);
    U64 heavy = p.bb[PAWN] | p.bb[6 + PAWN] | p.bb[ROOK] | p.bb[6 + ROOK] | p.bb[QUEEN] | p.bb[6 + QUEEN];
    if (!heavy && popcnt(all) <= 3) return 0;  // K vs K, K+minor vs K
    if (knownDraw(p)) return 0;
    int specialScore = 0;
    if (specialEndgame(p, specialScore)) return specialScore;

    int mg[2] = {0, 0}, eg[2] = {0, 0}, npm[2] = {0, 0};
    int phase = 0;
    int atkUnits[2] = {0, 0}, atkCount[2] = {0, 0};
    const U64 pawnAttBB[2] = {wpAttacks(p.bb[PAWN]), bpAttacks(p.bb[6 + PAWN])};

    for (int c = 0; c < 2; c++) {
        const int them = c ^ 1;
        const U64 ownPawns = p.bb[c * 6 + PAWN], enemyPawns = p.bb[them * 6 + PAWN];
        const int ksq = kingSq(p, c), eksq = kingSq(p, them);
        const U64 mobArea = ~(p.occ[c] | pawnAttBB[them]);
        const U64 zone = KING_ZONE_BB[them][eksq];
        const int up = c == WHITE ? 8 : -8;

        // pawns
        U64 b = ownPawns;
        while (b) {
            int sq = popLsb(b);
            int f = sq & 7, rr = c == WHITE ? (sq >> 3) : 7 - (sq >> 3);
            int idx = c == WHITE ? (sq ^ 56) : sq;
            int v = MAT[PAWN] + PST[0][idx];
            mg[c] += v;
            eg[c] += v;
            if (FILE_BB[f] & PASSED_BB[c][sq] & ownPawns) { mg[c] -= 8; eg[c] -= 16; }   // doubled
            if (!(ADJ_FILES_BB[f] & ownPawns)) { mg[c] -= 10; eg[c] -= 12; }              // isolated
            if (!(PASSED_BB[c][sq] & enemyPawns)) {                                        // passed
                mg[c] += PASSED_MG[rr];
                eg[c] += PASSED_EG[rr];
                int stop = sq + up;
                // A passed pawn is a race, not merely a pawn on an advanced rank.
                // Compare both kings' distance to promotion and account for whose
                // turn it is before estimating whether the defender can catch it.
                const int promotionSq = c == WHITE ? ((sq & 7) + 56) : (sq & 7);
                const int pawnMoves = 7 - rr + (p.side == c ? 0 : 1);
                const int enemyRace = DIST[eksq][promotionSq] - pawnMoves;
                const int ownRace = pawnMoves - DIST[ksq][promotionSq];
                eg[c] += std::max(-32, std::min(40, enemyRace * 8));
                eg[c] += std::max(-20, std::min(20, ownRace * 4));
                // Retain the immediate block-square term: it captures a different
                // feature from the promotion race above.
                eg[c] += (DIST[eksq][stop] - DIST[ksq][stop]) * std::max(0, rr - 1);
                if (all & bit(stop)) { mg[c] -= PASSED_MG[rr] / 4; eg[c] -= PASSED_EG[rr] / 4; }  // blocked
            }
        }

        // knights, bishops, rooks, queens
        for (int t = KNIGHT; t <= QUEEN; t++) {
            b = p.bb[c * 6 + t];
            const int m = t - 1;  // index into the mobility tables
            while (b) {
                int sq = popLsb(b);
                int idx = c == WHITE ? (sq ^ 56) : sq;
                int rr = c == WHITE ? (sq >> 3) : 7 - (sq >> 3);
                int v = MAT[t] + PST[t][idx];
                mg[c] += v;
                eg[c] += v;
                npm[c] += MAT[t];
                phase += PHASE[t];

                // Mild static penalty for pieces under enemy pressure.
                // Keep it deliberately smaller than a tactical SEE score:
                // this is positional guidance, not a claim that the piece is lost.
                U64 attackers = attackersTo(p, sq, all);
                U64 enemyAttackersBB = attackers & p.occ[them];
                int enemyAttackers = popcnt(enemyAttackersBB);
                int ownDefenders = popcnt(attackers & p.occ[c]);

                // Only count pressure from an attacker no more valuable than
                // the target. This avoids treating a queen's remote attack on
                // a pawn as reliable winning pressure in the static eval.
                int leastEnemyAttacker = 100000;
                U64 enemyScan = enemyAttackersBB;
                while (enemyScan) {
                    int attackerSq = popLsb(enemyScan);
                    int attackerPiece = p.board[attackerSq];
                    if (attackerPiece != NO_PIECE)
                        leastEnemyAttacker = std::min(leastEnemyAttacker, MAT[typeOf(attackerPiece)]);
                }

                if (enemyAttackers > 0 && leastEnemyAttacker <= MAT[t]) {
                    int pressure = 0;
                    if (ownDefenders == 0)
                        pressure = std::min(MAT[t] / 8, 55);
                    else if (enemyAttackers > ownDefenders)
                        pressure = std::min(MAT[t] / 16, 25);
                    mg[c] -= pressure;
                    eg[c] -= pressure / 2;
                }
                U64 att;
                switch (t) {
                    case KNIGHT: att = knightAtt[sq]; break;
                    case BISHOP: att = bishopAtt(sq, all); break;
                    case ROOK: att = rookAtt(sq, all); break;
                    default: att = bishopAtt(sq, all) | rookAtt(sq, all); break;
                }
                int n = popcnt(att & mobArea);
                mg[c] += (n - MOB_BASE[m]) * MOB_MG[m];
                eg[c] += (n - MOB_BASE[m]) * MOB_EG[m];
                if (att & zone) {
                    atkCount[c]++;
                    atkUnits[c] += ATK_WEIGHT[m] * popcnt(att & zone);
                }
                if ((t == KNIGHT || t == BISHOP) && rr >= 3 && rr <= 5 && (pawnAttBB[c] & bit(sq)) &&
                    !(SPAN_BB[c][sq] & enemyPawns)) {  // outpost
                    mg[c] += t == KNIGHT ? 20 : 10;
                    eg[c] += t == KNIGHT ? 12 : 6;
                }
                if (t == ROOK) {
                    U64 fb = FILE_BB[sq & 7];
                    if (!(fb & ownPawns)) {
                        bool open = !(fb & enemyPawns);
                        mg[c] += open ? 20 : 10;
                        eg[c] += open ? 10 : 5;
                    }
                    // In rook endings, a rook behind its own passed pawn is
                    // especially useful: it supports the advance without blocking it.
                    eg[c] += rookBehindPassedPawnBonus(p, c, sq);
                    if (rr == 6) {
                        int ekr = c == WHITE ? (eksq >> 3) : 7 - (eksq >> 3);
                        if (ekr == 7 || (enemyPawns & (0xFFULL << (c == WHITE ? 48 : 8)))) { mg[c] += 15; eg[c] += 20; }
                    }
                }
            }
        }
        if (popcnt(p.bb[c * 6 + BISHOP]) >= 2) { mg[c] += 30; eg[c] += 40; }

        // king: piece-square + pawn shield + open file
        mg[c] += KING_MG[c == WHITE ? (ksq ^ 56) : ksq];
        eg[c] += KING_EG[c == WHITE ? (ksq ^ 56) : ksq];
        int kf = ksq & 7;
        int shield = 0;
        for (int f2 = std::max(0, kf - 1); f2 <= std::min(7, kf + 1); f2++) {
            U64 pf = ownPawns & FILE_BB[f2] & PASSED_BB[c][ksq];
            if (!pf) {
                shield += 25;
            } else {
                int psq = c == WHITE ? lsb(pf) : msb(pf);
                int dist = std::abs((psq >> 3) - (ksq >> 3));
                if (dist >= 3) shield += 12;
                else if (dist == 2) shield += 4;
            }
        }
        mg[c] -= shield;
        if (!(FILE_BB[kf] & (ownPawns | enemyPawns))) mg[c] -= 15;
    }

    // king danger from enemy pieces attacking the king zone
    for (int c = 0; c < 2; c++) {
        int them = c ^ 1;
        if (atkCount[them] >= 2) {
            int pen = std::min(atkUnits[them] * atkUnits[them] / 10, 400);
            if (!p.bb[them * 6 + QUEEN]) pen /= 2;
            mg[c] -= pen;
        }
    }

    // mop-up: drive a lone king to the edge when the other side has a decisive material edge
    for (int c = 0; c < 2; c++) {
        int them = c ^ 1;
        if (npm[them] == 0 && !p.bb[them * 6 + PAWN] && npm[c] >= 500) {
            int ksq = kingSq(p, c), eksq = kingSq(p, them);
            int manhattan = std::abs((ksq >> 3) - (eksq >> 3)) + std::abs((ksq & 7) - (eksq & 7));
            eg[c] += 10 * centerDist(eksq) + 4 * (14 - manhattan);
        }
    }

    int egScale = 64;  // opposite-coloured bishops (with pawns only) are drawish
    if (popcnt(p.bb[BISHOP]) == 1 && popcnt(p.bb[6 + BISHOP]) == 1 && !p.bb[KNIGHT] && !p.bb[6 + KNIGHT] && !p.bb[ROOK] &&
        !p.bb[6 + ROOK] && !p.bb[QUEEN] && !p.bb[6 + QUEEN] &&
        (((p.bb[BISHOP] & LIGHT_SQ) != 0) != ((p.bb[6 + BISHOP] & LIGHT_SQ) != 0)))
        egScale = 32;

    int mgS = mg[0] - mg[1];
    int egS = (eg[0] - eg[1]) * egScale / 64;
    if (phase > 24) phase = 24;
    int score = (mgS * phase + egS * (24 - phase)) / 24;
    return (p.side == WHITE ? score : -score) + 10;  // +10 tempo
}

// ----------------------------------------------------------------------------
//  Search
// ----------------------------------------------------------------------------
static const int MAX_PLY = 128;
static const int MATE = 32000;
static const int MATE_IN_MAX = MATE - MAX_PLY;
static const int INF = 32001;
static const int NO_EVAL = -32002;

typedef std::chrono::steady_clock Clock;
static Clock::time_point startTime;
static int64_t softMs = 0, hardMs = 0;
static uint64_t nodeLimit = 0;
static bool quietMode = false;
static bool timedSearch = false;
static bool fixedTime = false;  // "go movetime": use the whole time, no early stop
static int moveOverhead = 50;
static int numThreads = 1;
static std::atomic<bool> stopFlag(false);     // set by the UCI "stop" command
static std::atomic<bool> abortSearch(false);  // tells every search thread to return at once
static std::vector<U64> gameKeys;             // keys of the positions of the game so far (last = current)
static int lmrTable[64][64];

static void initSearch() {
    for (int d = 0; d < 64; d++)
        for (int m = 0; m < 64; m++)
            lmrTable[d][m] = (d < 1 || m < 1) ? 0 : (int)(0.75 + std::log((double)d) * std::log((double)m) / 2.25);
}
static inline int64_t elapsedMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count();
}

// ---- Transposition table: 2-entry buckets, lock-free (key ^ data) so helper threads can share it ----
enum { TT_NONE = 0, TT_LOWER = 1, TT_UPPER = 2, TT_EXACT = 3 };
struct TTEntry {
    U64 k;  // key ^ d
    U64 d;  // move(32) | score(16) | depth(8) | flag(2) | age(6)
};
struct TTData {
    Move move;
    int score, depth, flag;
};
static std::vector<TTEntry> tt;
static U64 ttMask = 0;
static uint8_t ttAge = 0;

// Memory the system says it can still give us, in MB (0 when unknown).
static size_t availableMemoryMB() {
#ifdef __linux__
    if (FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), f)) {
            unsigned long long kb;
            if (std::sscanf(line, "MemAvailable: %llu kB", &kb) == 1) {
                std::fclose(f);
                return (size_t)(kb / 1024);
            }
        }
        std::fclose(f);
    }
#endif
    return 0;
}

static void ttResize(size_t mb) {
    mb = std::max<size_t>(1, std::min<size_t>(mb, 2048));
    const size_t avail = availableMemoryMB();
    if (avail && mb > avail / 2) mb = std::max<size_t>(1, avail / 2);  // never ask for more than half of the free memory
    size_t n = mb * 1024 * 1024 / sizeof(TTEntry);
    size_t p = 2;
    while (p * 2 <= n) p *= 2;
    try {
        std::vector<TTEntry> fresh(p, TTEntry{0, 0});
        tt.swap(fresh);
        ttMask = p - 1;
    } catch (const std::bad_alloc&) {
        std::printf("info string could not allocate %zu MB for the hash table, keeping the current one\n", mb);
        std::fflush(stdout);
        if (tt.empty()) {
            tt.assign(1 << 16, TTEntry{0, 0});
            ttMask = (1 << 16) - 1;
        }
    }
}
static void ttClear() { std::fill(tt.begin(), tt.end(), TTEntry{0, 0}); }
static inline int scoreToTT(int s, int ply) { return s >= MATE_IN_MAX ? s + ply : (s <= -MATE_IN_MAX ? s - ply : s); }
static inline int scoreFromTT(int s, int ply) { return s >= MATE_IN_MAX ? s - ply : (s <= -MATE_IN_MAX ? s + ply : s); }

static inline bool ttProbe(U64 key, TTData& out) {
    TTEntry* b = &tt[key & ttMask & ~1ULL];
    for (int i = 0; i < 2; i++) {
        U64 k = __atomic_load_n(&b[i].k, __ATOMIC_RELAXED);
        U64 d = __atomic_load_n(&b[i].d, __ATOMIC_RELAXED);
        if (d && (k ^ d) == key) {
            out.move = (Move)(d & 0xFFFFFFFFULL);
            out.score = (int)((d >> 32) & 0xFFFF) - 32768;
            out.depth = (int)((d >> 48) & 0xFF);
            out.flag = (int)((d >> 56) & 3);
            return true;
        }
    }
    return false;
}

static inline void ttWrite(TTEntry& e, U64 key, U64 d) {
    __atomic_store_n(&e.d, d, __ATOMIC_RELAXED);
    __atomic_store_n(&e.k, key ^ d, __ATOMIC_RELAXED);
}

static inline void ttStore(U64 key, Move m, int score, int depth, int flag) {
    TTEntry* b = &tt[key & ttMask & ~1ULL];
    int victim = 0, worst = 1 << 30;
    for (int i = 0; i < 2; i++) {
        U64 k = __atomic_load_n(&b[i].k, __ATOMIC_RELAXED);
        U64 d = __atomic_load_n(&b[i].d, __ATOMIC_RELAXED);
        const int relAge = ((int)ttAge - (int)(d >> 58)) & 63;
        if (d && (k ^ d) == key) {
            if (!m) m = (Move)(d & 0xFFFFFFFFULL);  // keep the old move when we have none
            const int oldDepth = (int)((d >> 48) & 0xFF);
            if (flag != TT_EXACT && depth + 3 < oldDepth && relAge == 0) {  // much deeper entry: only refresh its move
                ttWrite(b[i], key, (d & ~0xFFFFFFFFULL) | (U64)m);
                return;
            }
            victim = i;
            break;
        }
        const int value = d ? (int)((d >> 48) & 0xFF) - 2 * relAge : -1000;
        if (value < worst) {
            worst = value;
            victim = i;
        }
    }
    U64 nd = (U64)m | ((U64)(uint16_t)(score + 32768) << 32) | ((U64)(uint8_t)depth << 48) | ((U64)flag << 56) |
             ((U64)ttAge << 58);
    ttWrite(b[victim], key, nd);
}

// ---- Static exchange evaluation ----
static const int SEE_VAL[6] = {100, 320, 330, 500, 900, 20000};

static inline U64 attackersTo(const Position& p, int sq, U64 occ) {
    return (pawnAtt[BLACK][sq] & p.bb[PAWN]) | (pawnAtt[WHITE][sq] & p.bb[6 + PAWN]) |
           (knightAtt[sq] & (p.bb[KNIGHT] | p.bb[6 + KNIGHT])) | (kingAtt[sq] & (p.bb[KING] | p.bb[6 + KING])) |
           (bishopAtt(sq, occ) & (p.bb[BISHOP] | p.bb[6 + BISHOP] | p.bb[QUEEN] | p.bb[6 + QUEEN])) |
           (rookAtt(sq, occ) & (p.bb[ROOK] | p.bb[6 + ROOK] | p.bb[QUEEN] | p.bb[6 + QUEEN]));
}

// True if the exchange sequence started by move m wins at least `threshold` centipawns.
static bool seeGE(const Position& p, Move m, int threshold) {
    if (mPromo(m) || (mFlags(m) & (F_EP | F_CASTLE))) return 0 >= threshold;
    const int from = mFrom(m), to = mTo(m);
    int swap = (p.board[to] == NO_PIECE ? 0 : SEE_VAL[typeOf(p.board[to])]) - threshold;
    if (swap < 0) return false;
    swap = SEE_VAL[typeOf(p.board[from])] - swap;
    if (swap <= 0) return true;
    U64 occ = occAll(p) ^ bit(from) ^ bit(to);
    int stm = p.side;
    U64 attackers = attackersTo(p, to, occ);
    const U64 bishops = p.bb[BISHOP] | p.bb[6 + BISHOP] | p.bb[QUEEN] | p.bb[6 + QUEEN];
    const U64 rooks = p.bb[ROOK] | p.bb[6 + ROOK] | p.bb[QUEEN] | p.bb[6 + QUEEN];
    int res = 1;
    while (true) {
        stm ^= 1;
        attackers &= occ;
        const U64 mine = attackers & p.occ[stm];
        if (!mine) break;
        res ^= 1;
        U64 bb;
        if ((bb = mine & p.bb[stm * 6 + PAWN])) {
            if ((swap = SEE_VAL[PAWN] - swap) < res) break;
            occ ^= bb & -bb;
            attackers |= bishopAtt(to, occ) & bishops;
        } else if ((bb = mine & p.bb[stm * 6 + KNIGHT])) {
            if ((swap = SEE_VAL[KNIGHT] - swap) < res) break;
            occ ^= bb & -bb;
        } else if ((bb = mine & p.bb[stm * 6 + BISHOP])) {
            if ((swap = SEE_VAL[BISHOP] - swap) < res) break;
            occ ^= bb & -bb;
            attackers |= bishopAtt(to, occ) & bishops;
        } else if ((bb = mine & p.bb[stm * 6 + ROOK])) {
            if ((swap = SEE_VAL[ROOK] - swap) < res) break;
            occ ^= bb & -bb;
            attackers |= rookAtt(to, occ) & rooks;
        } else if ((bb = mine & p.bb[stm * 6 + QUEEN])) {
            if ((swap = SEE_VAL[QUEEN] - swap) < res) break;
            occ ^= bb & -bb;
            attackers |= (bishopAtt(to, occ) & bishops) | (rookAtt(to, occ) & rooks);
        } else {  // king
            return (attackers & ~p.occ[stm]) ? (res ^ 1) != 0 : res != 0;
        }
    }
    return res != 0;
}

static inline bool hasNonPawn(const Position& p, int c) {
    return (p.occ[c] & ~(p.bb[c * 6 + PAWN] | p.bb[c * 6 + KING])) != 0;
}

static inline int nonPawnMaterial(const Position& p, int c) {
    return popcnt(p.bb[c * 6 + KNIGHT]) * MAT[KNIGHT] +
           popcnt(p.bb[c * 6 + BISHOP]) * MAT[BISHOP] +
           popcnt(p.bb[c * 6 + ROOK]) * MAT[ROOK] +
           popcnt(p.bb[c * 6 + QUEEN]) * MAT[QUEEN];
}

// Null-move cutoffs are least trustworthy in low-material endgames, where
// passing can be better than making a legal move (zugzwang). Verify those
// fail-highs with a real search before accepting the cutoff.
static inline bool needsNullMoveVerification(const Position& p, int c, int depth) {
    return depth >= 8 &&
           nonPawnMaterial(p, c) <= MAT[ROOK] + MAT[BISHOP];
}

static inline void pickMove(MoveList& ml, int i) {
    int best = i;
    for (int j = i + 1; j < ml.count; j++)
        if (ml.scores[j] > ml.scores[best]) best = j;
    if (best != i) {
        std::swap(ml.moves[i], ml.moves[best]);
        std::swap(ml.scores[i], ml.scores[best]);
    }
}
static inline void gravity(int& h, int bonus) { h += bonus - h * std::abs(bonus) / 16384; }
static inline void gravity16(int16_t& h, int bonus) {
    int v = h;
    v += bonus - v * std::abs(bonus) / 16384;
    h = (int16_t)v;
}

struct Limits {
    int64_t wtime = -1, btime = -1, winc = 0, binc = 0, movetime = -1;
    int movestogo = 0;
    int depth = 0;
    uint64_t nodes = 0;
    bool infinite = false;
};

static std::string scoreStr(int s) {
    if (s >= MATE_IN_MAX) return "mate " + std::to_string((MATE - s + 1) / 2);
    if (s <= -MATE_IN_MAX) return "mate -" + std::to_string((MATE + s + 1) / 2);
    return "cp " + std::to_string(s);
}

static void checkLimits();
static uint64_t allNodes();

// Lazy-SMP depth skipping pattern for helper threads
static const int SKIP_SIZE[20] = {1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4};
static const int SKIP_PHASE[20] = {0, 1, 0, 1, 2, 3, 0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5, 6, 7};

// All per-thread search state lives here, so several threads can search at once.
struct Searcher {
    int id = 0;
    uint64_t nodes = 0;
    std::atomic<uint64_t> sharedNodes{0};
    int history[2][64][64];
    struct PawnCorrectionEntry { U64 key; int16_t value; int16_t pad; };
    static const int PAWN_CORRECTION_SIZE = 1 << 14;
    PawnCorrectionEntry pawnCorrection[PAWN_CORRECTION_SIZE];
    PawnCorrectionEntry pieceCorrection[PAWN_CORRECTION_SIZE];
#if CAT_ZERO_CAPTURE_HISTORY
    int16_t captureHist[12][64][6];
#endif
    int16_t contHist[12][64][12][64];
    Move counter[12][64];
    Move killers[MAX_PLY + 2][2];
    Move pvTable[MAX_PLY + 2][MAX_PLY + 2];
    int pvLen[MAX_PLY + 2];
    int evalStack[MAX_PLY + 4];
    Move moveStack[MAX_PLY + 4];
    int pieceStack[MAX_PLY + 4];
    U64 keyStack[4096 + MAX_PLY];
    int keyCount = 0;

    void clear() {
        std::memset(history, 0, sizeof(history));
        std::memset(pawnCorrection, 0, sizeof(pawnCorrection));
        std::memset(pieceCorrection, 0, sizeof(pieceCorrection));
#if CAT_ZERO_CAPTURE_HISTORY
        std::memset(captureHist, 0, sizeof(captureHist));
#endif
        std::memset(contHist, 0, sizeof(contHist));
        std::memset(counter, 0, sizeof(counter));
        std::memset(killers, 0, sizeof(killers));
    }

    inline int correctedEval(const Position& pos) const {
        return evaluate(pos) + pawnCorrectionValue(pawnStructureKey(pos)) +
               pieceCorrectionValue(piecePlacementKey(pos));
    }

    inline int pawnCorrectionValue(U64 key) const {
        const PawnCorrectionEntry& entry = pawnCorrection[key & (PAWN_CORRECTION_SIZE - 1)];
        return entry.key == key ? std::max(-64, std::min(64, (int)entry.value / 32)) : 0;
    }

    inline void updatePawnCorrection(U64 key, int error, int depth) {
        PawnCorrectionEntry& entry = pawnCorrection[key & (PAWN_CORRECTION_SIZE - 1)];
        if (entry.key != key) { entry.key = key; entry.value = 0; }
        const int bonus = std::max(-512, std::min(512, error * std::min(depth, 8) * 2));
        gravity16(entry.value, bonus);
    }

    inline int pieceCorrectionValue(U64 key) const {
        const PawnCorrectionEntry& entry = pieceCorrection[key & (PAWN_CORRECTION_SIZE - 1)];
        return entry.key == key ? std::max(-48, std::min(48, (int)entry.value / 40)) : 0;
    }

    inline void updatePieceCorrection(U64 key, int error, int depth) {
        PawnCorrectionEntry& entry = pieceCorrection[key & (PAWN_CORRECTION_SIZE - 1)];
        if (entry.key != key) { entry.key = key; entry.value = 0; }
        const int bonus = std::max(-384, std::min(384, error * std::min(depth, 6)));
        gravity16(entry.value, bonus);
    }

    inline void countNode() {
        nodes++;
        // Publish every node when a node limit is active; otherwise batch updates
        // to keep Lazy-SMP accounting cheap.
        if (nodeLimit || (nodes & 1023) == 0)
            sharedNodes.store(nodes, std::memory_order_relaxed);
        if (id == 0 && (nodeLimit || (nodes & 1023) == 0)) checkLimits();
    }

    bool isRepetition(const Position& p, int ply) const {
        const int n = keyCount;
        int limit = std::min(p.halfmove, n - 1);

        // A null move creates a synthetic position. Do not use history from
        // before the most recent null move in this search subtree.
        for (int j = ply; j >= 1; --j) {
            if (pieceStack[j] == NO_PIECE) {
                limit = std::min(limit, ply - j - 1);
                break;
            }
        }

        for (int i = 4; i <= limit; i += 2)
            if (keyStack[n - 1 - i] == p.key) return true;
        return false;
    }

    void scoreMoves(const Position& p, MoveList& ml, Move ttMove, int ply, bool qs) {
        const int us = p.side;
        const int prevPc = pieceStack[ply];
        const int prevTo = prevPc != NO_PIECE ? mTo(moveStack[ply]) : 0;
        const Move cm = prevPc != NO_PIECE ? counter[prevPc][prevTo] : 0;
        for (int i = 0; i < ml.count; i++) {
            const Move m = ml.moves[i];
            const int from = mFrom(m), to = mTo(m);
            const int pc = p.board[from];
            int sc;
            if (m == ttMove) {
                sc = 2000000;
            } else if (mPromo(m)) {
                sc = mPromo(m) == QUEEN ? 1100000 : -100000;
            } else {
                const int victim = (mFlags(m) & F_EP) ? PAWN : (p.board[to] != NO_PIECE ? typeOf(p.board[to]) : NO_TYPE);
                if (victim != NO_TYPE) {
                    const int attacker = typeOf(pc);
                    const int mvv = victim * 16 + (5 - attacker);
                    int learned = 0;
#if CAT_ZERO_CAPTURE_HISTORY
                    learned = captureHist[pc][to][victim] / 16;
#endif
                    const bool good = qs || SEE_VAL[victim] >= SEE_VAL[attacker] || seeGE(p, m, 0);
                    sc = (good ? 1000000 : -200000) + mvv + learned;
                } else if (qs) {
                    sc = 0;
                } else if (m == killers[ply][0]) {
                    sc = 900000;
                } else if (m == killers[ply][1]) {
                    sc = 800000;
                } else if (m == cm) {
                    sc = 700000;
                } else {
                    sc = history[us][from][to] + (prevPc != NO_PIECE ? contHist[prevPc][prevTo][pc][to] : 0);
                }
            }
            ml.scores[i] = sc;
        }
    }

    int qsearch(Position& pos, int alpha, int beta, int ply) {
        pvLen[ply] = ply;
        if (abortSearch.load(std::memory_order_relaxed)) return 0;
        countNode();
        const bool inCheck = isInCheck(pos);
        const int mover = pos.side;
        if (pos.halfmove >= 100) return (inCheck && !hasLegalMove(pos)) ? -MATE + ply : 0;
        int tablebaseScore = 0;
        if (ply > 0 && syzygyProbeWdl(pos, ply, tablebaseScore)) return tablebaseScore;
        if (ply >= MAX_PLY - 1) {
            // At the hard horizon, never use stand-pat while in check.
            // Search every legal evasion one ply and score terminal child positions exactly.
            if (!inCheck) return hasLegalMove(pos) ? correctedEval(pos) : 0;

            MoveList evasions;
            genMoves(pos, evasions, false);
            int bestEvasion = -INF;
            int legalEvasions = 0;
            for (int i = 0; i < evasions.count; ++i) {
                ScopedMove made(pos, evasions.moves[i]);
                Position& child = pos;
                if (kingExposed(child, mover)) continue;
                ++legalEvasions;

                const bool childInCheck = isInCheck(child);
                if (!hasLegalMove(child)) {
                    const int score = childInCheck ? MATE - (ply + 1) : 0;
                    bestEvasion = std::max(bestEvasion, score);
                } else if (childInCheck) {
                    // A checking evasion needs another search ply; use a neutral
                    // horizon score rather than evaluating a checked king statically.
                    bestEvasion = std::max(bestEvasion, 0);
                } else {
                    bestEvasion = std::max(bestEvasion, -correctedEval(child));
                }
            }
            return legalEvasions ? bestEvasion : -MATE + ply;
        }

        const bool pvNodeQ = (beta - alpha) > 1;
        TTData qt;
        if (!pvNodeQ && ttProbe(transpositionKey(pos), qt)) {
            const int ts = scoreFromTT(qt.score, ply);
            if (qt.flag == TT_EXACT || (qt.flag == TT_LOWER && ts >= beta) || (qt.flag == TT_UPPER && ts <= alpha)) {
                // A TT hit must not hide a stalemate at the quiescence horizon.
                if (!inCheck && !hasLegalMove(pos)) return 0;
                return ts;
            }
        }

        const int origAlphaQ = alpha;
        int best = -INF, standPat = 0;
        if (!inCheck) {
            standPat = best = correctedEval(pos);
            if (best >= beta) return hasLegalMove(pos) ? best : 0;
            if (best > alpha) alpha = best;
        }

        MoveList ml;
        genMoves(pos, ml, !inCheck);
        scoreMoves(pos, ml, 0, ply, true);
        int legal = 0;
        for (int i = 0; i < ml.count; i++) {
            pickMove(ml, i);
            const Move m = ml.moves[i];
            if (!inCheck && !mPromo(m)) {
                const int victim = (mFlags(m) & F_EP) ? PAWN : typeOf(pos.board[mTo(m)]);
                if (standPat + SEE_VAL[victim] + 200 < alpha) continue;  // delta pruning
                if (!seeGE(pos, m, 0)) continue;                          // losing capture
            }
            ScopedMove made(pos, m);
            Position& np = pos;
            if (kingExposed(np, mover)) continue;
            legal++;
            const int score = -qsearch(np, -beta, -alpha, ply + 1);
            if (abortSearch.load(std::memory_order_relaxed)) return 0;
            if (score > best) {
                best = score;
                if (score > alpha) {
                    alpha = score;
                    if (alpha >= beta) break;
                }
            }
        }

        if (inCheck && legal == 0) return -MATE + ply;
        // Captures-only generation can return no moves in ordinary positions.
        // Only declare stalemate after confirming that no legal quiet move exists.
        if (!inCheck && legal == 0 && !hasLegalMove(pos)) return 0;

        if (!abortSearch.load(std::memory_order_relaxed))
            ttStore(transpositionKey(pos), 0, scoreToTT(best, ply), 0, best >= beta ? TT_LOWER : (best > origAlphaQ ? TT_EXACT : TT_UPPER));
        return best;
    }

    int negamax(Position& pos, int depth, int alpha, int beta, int ply, bool allowNull) {
        pvLen[ply] = ply;
        if (abortSearch.load(std::memory_order_relaxed)) return 0;
        const bool pvNode = (beta - alpha) > 1;
        const bool root = (ply == 0);
        const int us = pos.side;
        const bool inCheck = isInCheck(pos);

        // The fifty-move claim applies at the root too. Checkmate still
        // takes precedence if the side to move has no legal evasion.
        if (pos.halfmove >= 100)
            return (inCheck && !hasLegalMove(pos)) ? -MATE + ply : 0;
        if (!root) {
            if (isRepetition(pos, ply)) return 0;
            int tablebaseScore = 0;
            if (syzygyProbeWdl(pos, ply, tablebaseScore)) return tablebaseScore;
            if (ply >= MAX_PLY - 1) return qsearch(pos, alpha, beta, ply);
            alpha = std::max(alpha, -MATE + ply);  // mate distance pruning
            beta = std::min(beta, MATE - ply - 1);
            if (alpha >= beta) return alpha;
        }
        if (inCheck) depth++;  // check extension
        if (depth <= 0) return qsearch(pos, alpha, beta, ply);
        countNode();

        TTData tte;
        const bool ttHit = ttProbe(transpositionKey(pos), tte);
        const Move ttMove = ttHit ? tte.move : 0;
        if (ttHit && !pvNode && tte.depth >= depth) {
            const int ts = scoreFromTT(tte.score, ply);
            if (tte.flag == TT_EXACT || (tte.flag == TT_LOWER && ts >= beta) || (tte.flag == TT_UPPER && ts <= alpha))
                return ts;
        }

        int staticEval = NO_EVAL;
        if (!inCheck) {
            staticEval = correctedEval(pos);
        }
        evalStack[ply] = staticEval;
        const bool improving = !inCheck && ply >= 2 && evalStack[ply - 2] != NO_EVAL && staticEval > evalStack[ply - 2];

        if (!pvNode && !inCheck) {
            // reverse futility pruning
            if (depth <= 7 && staticEval - (75 * depth - (improving ? 50 : 0)) >= beta) return staticEval;
            // null-move pruning
            if (allowNull && depth >= 3 && staticEval >= beta && nonPawnMaterial(pos, us) >= MAT[ROOK]) {
                const int R = 3 + depth / 4 + std::min((staticEval - beta) / 200, 2);
                Position np = pos;
                makeNull(np);
                keyStack[keyCount++] = np.key;
                moveStack[ply + 1] = 0;
                pieceStack[ply + 1] = NO_PIECE;
                const int sc = -negamax(np, depth - 1 - R, -beta, -beta + 1, ply + 1, false);
                keyCount--;
                if (abortSearch.load(std::memory_order_relaxed)) return 0;
                if (sc >= beta) {
                    if (needsNullMoveVerification(pos, us, depth)) {
                        const int verify = negamax(pos, depth - R, beta - 1, beta, ply, false);
                        if (abortSearch.load(std::memory_order_relaxed)) return 0;
                        if (verify < beta) {
                            // The null fail-high was not confirmed; search legal moves.
                        } else {
                            return verify >= MATE_IN_MAX ? beta : verify;
                        }
                    } else {
                        return sc >= MATE_IN_MAX ? beta : sc;
                    }
                }
            }
        }
        if (depth >= 4 && !ttMove) depth--;  // internal iterative reduction

        MoveList ml;
        genMoves(pos, ml, false);
        scoreMoves(pos, ml, ttMove, ply, false);

        const int prevPc = pieceStack[ply];
        const int prevTo = prevPc != NO_PIECE ? mTo(moveStack[ply]) : 0;
        const Move cm = prevPc != NO_PIECE ? counter[prevPc][prevTo] : 0;

        int bestScore = -INF;
        Move bestMove = 0;
        const int origAlpha = alpha;
        int legal = 0;
        Move quiets[64];
        int quietPieces[64];
        int nQuiets = 0;
#if CAT_ZERO_CAPTURE_HISTORY
        Move captures[64];
        int capturePieces[64], captureVictims[64];
        int nCaptures = 0;
#endif
        bool skipQuiets = false;

        for (int i = 0; i < ml.count; i++) {
            pickMove(ml, i);
            const Move m = ml.moves[i];
            const int from = mFrom(m), to = mTo(m), pc = pos.board[from];
            const int capturedType = (mFlags(m) & F_EP) ? PAWN :
                                     (pos.board[to] != NO_PIECE ? typeOf(pos.board[to]) : NO_TYPE);
            const bool isCap = capturedType != NO_TYPE;
            const bool quiet = !isCap && !mPromo(m);
            if (skipQuiets && quiet) continue;

            // These pruning tests need the parent position, before Make.
            const bool pruneMaterial = !root && bestScore > -MATE_IN_MAX && hasNonPawn(pos, us);
            const bool quietSeeBad = pruneMaterial && quiet && !inCheck && depth <= 6 &&
                                     !seeGE(pos, m, -30 * depth * depth);
            const bool captureSeeBad = pruneMaterial && isCap && !inCheck && depth <= 5 &&
                                       !seeGE(pos, m, -90 * depth);

            ScopedMove made(pos, m);
            Position& np = pos;
            if (kingExposed(np, us)) continue;
            legal++;

            const int histScore =
                quiet ? history[us][from][to] + (prevPc != NO_PIECE ? contHist[prevPc][prevTo][pc][to] : 0) : 0;
            const bool givesCheck = (quiet && legal > 1) ? isInCheck(np) : false;

            // shallow-depth pruning
            if (pruneMaterial) {
                if (quiet) {
                    const int lmp = (3 + depth * depth) / (improving ? 1 : 2);
                    if (!inCheck && depth <= 6 && legal > lmp) {
                        skipQuiets = true;
                        continue;
                    }
                    if (!pvNode && !inCheck && depth <= 6 && !givesCheck && staticEval + 100 + 80 * depth <= alpha)
                        continue;  // futility
                    if (!inCheck && depth <= 6 && !givesCheck && quietSeeBad) continue;
                } else if (captureSeeBad) {
                    continue;
                }
            }

            keyStack[keyCount++] = np.key;
            moveStack[ply + 1] = m;
            pieceStack[ply + 1] = pc;
            const int newDepth = depth - 1;
            int score;
            if (legal == 1) {
                score = -negamax(np, newDepth, -beta, -alpha, ply + 1, true);
            } else {
                int r = 0;
                if (depth >= 3 && legal >= 4 && quiet) {
                    r = lmrTable[std::min(depth, 63)][std::min(legal, 63)];
                    if (!improving) r++;
                    if (pvNode) r--;
                    if (inCheck) r--;
                    if (givesCheck) r--;
                    if (m == killers[ply][0] || m == killers[ply][1] || m == cm) r--;
                    r -= std::max(-2, std::min(2, histScore / 8192));
                    r = std::max(0, std::min(r, newDepth - 1));
                }
                score = -negamax(np, newDepth - r, -alpha - 1, -alpha, ply + 1, true);
                if (score > alpha && r > 0) score = -negamax(np, newDepth, -alpha - 1, -alpha, ply + 1, true);
                if (score > alpha && score < beta) score = -negamax(np, newDepth, -beta, -alpha, ply + 1, true);
            }
            keyCount--;
            if (abortSearch.load(std::memory_order_relaxed)) return 0;

            if (score > bestScore) {
                bestScore = score;
                bestMove = m;
                if (score > alpha) {
                    alpha = score;
                    pvTable[ply][ply] = m;
                    for (int j = ply + 1; j < pvLen[ply + 1]; j++) pvTable[ply][j] = pvTable[ply + 1][j];
                    pvLen[ply] = pvLen[ply + 1];
                    if (alpha >= beta) {
                        const int bonus = std::min(150 * depth - 50, 1500);
                        if (quiet) {
                            gravity(history[us][from][to], bonus);
                            if (prevPc != NO_PIECE) {
                                gravity16(contHist[prevPc][prevTo][pc][to], bonus);
                                counter[prevPc][prevTo] = m;
                            }
                            for (int j = 0; j < nQuiets; j++) {
                                const Move q = quiets[j];
                                const int qf = mFrom(q), qt = mTo(q), qp = quietPieces[j];
                                gravity(history[us][qf][qt], -bonus);
                                if (prevPc != NO_PIECE) gravity16(contHist[prevPc][prevTo][qp][qt], -bonus);
                            }
                            if (killers[ply][0] != m) {
                                killers[ply][1] = killers[ply][0];
                                killers[ply][0] = m;
                            }
#if CAT_ZERO_CAPTURE_HISTORY
                        } else if (isCap) {
                            gravity16(captureHist[pc][to][capturedType], bonus);
                            for (int j = 0; j < nCaptures; j++) {
                                const Move q = captures[j];
                                const int qt = mTo(q), qpc = capturePieces[j], qv = captureVictims[j];
                                gravity16(captureHist[qpc][qt][qv], -bonus);
                            }
#endif
                        }
                        break;
                    }
                }
            }
            if (quiet && nQuiets < 64) {
                quiets[nQuiets] = m;
                quietPieces[nQuiets++] = pc;
            }
#if CAT_ZERO_CAPTURE_HISTORY
            else if (isCap && nCaptures < 64) {
                captures[nCaptures] = m;
                capturePieces[nCaptures] = pc;
                captureVictims[nCaptures] = capturedType;
                ++nCaptures;
            }
#endif
        }

        if (legal == 0) return inCheck ? -MATE + ply : 0;
        const int flag = bestScore >= beta ? TT_LOWER : (bestScore > origAlpha ? TT_EXACT : TT_UPPER);
        // Learn only from completed, non-mate searches with a useful lower/exact bound.
        if (!inCheck && depth >= 2 && flag != TT_UPPER &&
            std::abs(bestScore) < MATE_IN_MAX && staticEval != NO_EVAL) {
            const int correctionError = (bestScore - staticEval) / 2;
            updatePawnCorrection(pawnStructureKey(pos), correctionError, depth);
            updatePieceCorrection(piecePlacementKey(pos), correctionError, depth);
        }
        ttStore(transpositionKey(pos), bestMove, scoreToTT(bestScore, ply), std::min(depth, 127), flag);
        return bestScore;
    }

    // Iterative deepening. The main thread (id 0) prints the UCI info lines and obeys the time limits.
    Move iterate(const Position& root, int maxDepth, bool isMain, Move fallback) {
        Position pos = root;
        keyCount = 0;
        for (U64 k : gameKeys) keyStack[keyCount++] = k;
        nodes = 0;
        sharedNodes.store(0, std::memory_order_relaxed);
        std::memset(killers, 0, sizeof(killers));
        for (int c = 0; c < 2; c++)
            for (int a = 0; a < 64; a++)
                for (int b = 0; b < 64; b++) history[c][a][b] /= 2;
        pieceStack[0] = NO_PIECE;
        moveStack[0] = 0;

        Move best = fallback;
        int prevScore = 0;
        const int hi = id > 0 ? (id - 1) % 20 : 0;
        for (int d = 1; d <= maxDepth; d++) {
            if (!isMain && ((d + SKIP_PHASE[hi]) / SKIP_SIZE[hi]) % 2) continue;
            int alpha = -INF, beta = INF, delta = 25;
            if (d >= 5) {
                alpha = std::max(prevScore - delta, -INF);
                beta = std::min(prevScore + delta, INF);
            }
            int score = 0;
            while (true) {
                score = negamax(pos, d, alpha, beta, 0, false);
                if (abortSearch.load(std::memory_order_relaxed)) break;
                if (score <= alpha) {
                    beta = (alpha + beta) / 2;
                    alpha = std::max(score - delta, -INF);
                } else if (score >= beta) {
                    beta = std::min(score + delta, INF);
                } else {
                    break;
                }
                delta += delta / 2 + 5;
            }
            if (abortSearch.load(std::memory_order_relaxed)) break;
            if (pvLen[0] > 0 && pvTable[0][0] != 0) best = pvTable[0][0];
            prevScore = score;

            if (isMain) {
                if (!quietMode) {
                    const int64_t ms = elapsedMs();
                    const uint64_t n = allNodes();
                    std::string pv;
                    for (int i = 0; i < pvLen[0]; i++) pv += " " + moveToStr(pvTable[0][i]);
                    std::printf("info depth %d score %s nodes %llu nps %llu time %lld pv%s\n", d, scoreStr(score).c_str(),
                                (unsigned long long)n, (unsigned long long)(ms > 0 ? n * 1000 / ms : n), (long long)ms,
                                pv.c_str());
                    std::fflush(stdout);
                }
                if (softMs > 0 && !fixedTime && elapsedMs() >= softMs) break;
                if (timedSearch && std::abs(score) >= MATE_IN_MAX) break;
            }
        }
        return best;
    }
};

static bool searchSuite() {
    bool ok = true;
    Position stalemate;
    const bool parsed = setFen(stalemate, "7k/5K2/6Q1/8/8/8/8/8 b - - 0 1");
    Searcher q;
    q.clear();
    q.pieceStack[0] = NO_PIECE;
    q.moveStack[0] = 0;
    q.keyCount = 1;
    if (parsed) q.keyStack[0] = stalemate.key;
    ttClear();
    abortSearch = false;

    const int staleScore = parsed ? q.qsearch(stalemate, -INF, INF, 0) : 12345;
    const bool stalemateGood = parsed && staleScore == 0;
    ok &= stalemateGood;
    std::printf("%s queen-on-board stalemate at qsearch horizon (score %d)\n",
                stalemateGood ? "OK  " : "FAIL", staleScore);

    const int staticScore = parsed ? evaluate(stalemate) : 0;
    ttClear();  // Force the stand-pat beta-cutoff path, not the TT-hit path.
    const int cutoffScore = parsed ? q.qsearch(stalemate, -INF, staticScore - 1, 0) : 12345;
    const bool cutoffGood = parsed && cutoffScore == 0;
    ok &= cutoffGood;
    std::printf("%s stalemate detected before stand-pat beta cutoff\n", cutoffGood ? "OK  " : "FAIL");

    Position horizonMate, horizonCheck;
    const bool horizonMateParsed = setFen(horizonMate, "7k/6Q1/5K2/8/8/8/8/8 b - - 0 1");
    const bool horizonCheckParsed = setFen(horizonCheck, "7k/8/8/8/8/8/8/K6R b - - 0 1");
    ttClear();
    const int horizonMateScore = horizonMateParsed
        ? q.qsearch(horizonMate, -INF, INF, MAX_PLY - 1) : 12345;
    const bool horizonMateGood = horizonMateParsed && isInCheck(horizonMate) &&
        !hasLegalMove(horizonMate) && horizonMateScore == -MATE + MAX_PLY - 1;
    ok &= horizonMateGood;
    std::printf("%s checkmate is recognized at the hard qsearch horizon\n",
                horizonMateGood ? "OK  " : "FAIL");
    ttClear();
    const int horizonCheckScore = horizonCheckParsed
        ? q.qsearch(horizonCheck, -INF, INF, MAX_PLY - 1) : 12345;
    const bool horizonCheckGood = horizonCheckParsed && isInCheck(horizonCheck) &&
        hasLegalMove(horizonCheck) && horizonCheckScore > -MATE_IN_MAX &&
        horizonCheckScore < MATE_IN_MAX;
    ok &= horizonCheckGood;
    std::printf("%s checked king with legal evasions is not scored as mate\n",
                horizonCheckGood ? "OK  " : "FAIL");

    Position mateInOne;
    const bool mateInOneParsed = setFen(mateInOne, "7k/8/5KQ1/8/8/8/8/8 w - - 0 1");
    Searcher mateSearch;
    mateSearch.clear();
    mateSearch.keyCount = 1;
    if (mateInOneParsed) mateSearch.keyStack[0] = mateInOne.key;
    ttClear();
    const int mateInOneScore = mateInOneParsed
        ? mateSearch.negamax(mateInOne, 2, -INF, INF, 0, true) : 0;
    const bool mateInOneGood = mateInOneParsed && mateInOneScore == MATE - 1;
    ok &= mateInOneGood;
    std::printf("%s mate-in-one is found before search pruning (score %d)\n",
                mateInOneGood ? "OK  " : "FAIL", mateInOneScore);

    // Regression guard: this queen retreat is not check and must leave the
    // defending king with legal moves. It caught a false mate shortcut.
    Position queenRetreat;
    const bool queenRetreatParsed = setFen(queenRetreat, "7k/5K2/6Q1/8/8/8/8/8 w - - 0 1");
    const Move queenRetreatMove = queenRetreatParsed ? parseMove(queenRetreat, "g6g2") : 0;
    if (queenRetreatMove) makeMove(queenRetreat, queenRetreatMove);
    const bool falseMateGuardGood = queenRetreatParsed && queenRetreatMove &&
        !isInCheck(queenRetreat) && hasLegalMove(queenRetreat);
    ok &= falseMateGuardGood;
    std::printf("%s queen retreat is not a false checkmate\\n",
                falseMateGuardGood ? "OK  " : "FAIL");

    Position start;
    const bool startParsed = setFen(start, START_FEN);
    Searcher quiet;
    quiet.clear();
    quiet.pieceStack[0] = NO_PIECE;
    quiet.moveStack[0] = 0;
    ttClear();
    const int quietScore = startParsed ? quiet.qsearch(start, -INF, INF, 0) : 12345;
    const bool quietGood = startParsed && quietScore == evaluate(start);
    ok &= quietGood;
    std::printf("%s non-stalemate quiet position keeps stand-pat score\n", quietGood ? "OK  " : "FAIL");

    // Exhaustively validate the KPK table against every legal successor.
    const bool kpkClosureGood = kpk::verify();
    ok &= kpkClosureGood;

    Position kpkWin, kpkDraw, kpkBlackWin, kpkFileMirror, kbnk;
    const bool endgamePositionsParsed =
        setFen(kpkWin, "2k5/P7/K7/8/8/8/8/8 w - - 0 1") &&
        setFen(kpkDraw, "8/8/8/8/8/k7/P7/K7 w - - 0 1") &&
        setFen(kpkBlackWin, "8/8/8/8/8/K7/p7/2k5 b - - 0 1") &&
        setFen(kpkFileMirror, "5k2/7P/7K/8/8/8/8/8 w - - 0 1") &&
        setFen(kbnk, "k7/8/8/8/2B1K3/5N2/8/8 w - - 0 1");
    int kpkWinScore = 0, kpkDrawScore = 9999, kpkBlackScore = 0,
        kpkMirrorScore = 0, kbnkScore = 0;
    const bool kpkExamplesGood = endgamePositionsParsed &&
        specialEndgame(kpkWin, kpkWinScore) && kpkWinScore >= 500 &&
        specialEndgame(kpkDraw, kpkDrawScore) && kpkDrawScore == 0 &&
        specialEndgame(kpkBlackWin, kpkBlackScore) && kpkBlackScore >= 500 &&
        specialEndgame(kpkFileMirror, kpkMirrorScore) && kpkMirrorScore >= 500 &&
        specialEndgame(kbnk, kbnkScore) && kbnkScore >= 700;
    ok &= kpkExamplesGood;
    std::printf("%s KPK win/draw, colour/file normalization, and KBNK guidance examples\n",
                kpkExamplesGood ? "OK  " : "FAIL");

    Position kpkFifty = kpkWin;
    kpkFifty.halfmove = 100;
    Searcher fiftyRoot;
    fiftyRoot.clear();
    fiftyRoot.keyCount = 1;
    fiftyRoot.keyStack[0] = kpkFifty.key;
    ttClear();
    const int kpkFiftyScore = fiftyRoot.negamax(kpkFifty, 2, -INF, INF, 0, true);

    Position mateAtFifty;
    const bool mateAtFiftyParsed = setFen(mateAtFifty, "7k/5KQ1/8/8/8/8/8/8 b - - 100 1");
    Searcher mateAtFiftySearch;
    mateAtFiftySearch.clear();
    mateAtFiftySearch.keyCount = 1;
    if (mateAtFiftyParsed) mateAtFiftySearch.keyStack[0] = mateAtFifty.key;
    ttClear();
    const int mateAtFiftyScore = mateAtFiftyParsed
        ? mateAtFiftySearch.negamax(mateAtFifty, 2, -INF, INF, 0, true) : 0;
    const bool rootFiftyRuleGood = kpkFiftyScore == 0 && mateAtFiftyParsed &&
        isInCheck(mateAtFifty) && !hasLegalMove(mateAtFifty) &&
        mateAtFiftyScore == -MATE;
    ok &= rootFiftyRuleGood;
    std::printf("%s root fifty-move draw, while checkmate still takes precedence\n",
                rootFiftyRuleGood ? "OK  " : "FAIL");

    Searcher repetition;
    repetition.clear();
    repetition.keyCount = 5;
    repetition.keyStack[0] = stalemate.key;
    repetition.keyStack[4] = stalemate.key;
    repetition.pieceStack[1] = KNIGHT;
    repetition.pieceStack[2] = NO_PIECE; // synthetic null move
    repetition.pieceStack[3] = KNIGHT;
    repetition.pieceStack[4] = KNIGHT;
    Position repetitionPos = stalemate;
    repetitionPos.halfmove = 99;
    const bool repetitionGood = !repetition.isRepetition(repetitionPos, 4);
    ok &= repetitionGood;
    std::printf("%s repetition history stops at a null move\n", repetitionGood ? "OK  " : "FAIL");

    Position clockA = stalemate, clockB = stalemate;
    clockA.halfmove = 0;
    clockB.halfmove = 99;
    const bool rule50KeyGood = transpositionKey(clockA) != transpositionKey(clockB);
    ok &= rule50KeyGood;
    std::printf("%s TT key distinguishes fifty-move clock\n", rule50KeyGood ? "OK  " : "FAIL");

    Position lowMaterialNmp, queenMaterialNmp;
    const bool nmpPositionsParsed =
        setFen(lowMaterialNmp, "7k/8/8/8/8/8/6RB/K7 w - - 0 1") &&
        setFen(queenMaterialNmp, "7k/8/8/8/8/8/6Q1/K7 w - - 0 1");
    int syzygyWinScore = 0, syzygyLossScore = 0, syzygyDrawScore = 9999;
    const bool syzygyScoreGood =
        syzygyWdlToScore(TB_WIN, 5, syzygyWinScore) && syzygyWinScore == SYZYGY_WIN_SCORE - 5 &&
        syzygyWdlToScore(TB_LOSS, 5, syzygyLossScore) && syzygyLossScore == -SYZYGY_WIN_SCORE + 5 &&
        syzygyWdlToScore(TB_CURSED_WIN, 5, syzygyDrawScore) && syzygyDrawScore == 0 &&
        syzygyWdlToScore(TB_BLESSED_LOSS, 5, syzygyDrawScore) && syzygyDrawScore == 0;
    ok &= syzygyScoreGood;
    std::printf("%s Syzygy WDL scoring respects cursed wins and blessed losses as draws\n",
                syzygyScoreGood ? "OK  " : "FAIL");

    const bool nmpVerifyGood = nmpPositionsParsed &&
        needsNullMoveVerification(lowMaterialNmp, WHITE, 8) &&
        !needsNullMoveVerification(lowMaterialNmp, WHITE, 7) &&
        !needsNullMoveVerification(queenMaterialNmp, WHITE, 10);
    ok &= nmpVerifyGood;
    std::printf("%s null-move verification is limited to deep low-material fail-highs\n",
                nmpVerifyGood ? "OK  " : "FAIL");

    Position loneMinor;
    const bool minorParsed = setFen(loneMinor, "7k/8/8/8/8/8/8/KB6 w - - 0 1");
    const bool nullGuardGood = minorParsed && nonPawnMaterial(loneMinor, WHITE) < MAT[ROOK];
    ok &= nullGuardGood;
    std::printf("%s null-move material guard rejects lone minor\n", nullGuardGood ? "OK  " : "FAIL");

    Position pawnA, pawnB, pawnC;
    const bool pawnParsed =
        setFen(pawnA, "7k/8/8/3p4/4P3/8/8/K7 w - - 0 1") &&
        setFen(pawnB, "7k/8/8/3p4/4P3/8/8/KN6 w - - 0 1") &&
        setFen(pawnC, "7k/8/8/2pp4/4P3/8/8/K7 w - - 0 1");
    const U64 pawnKeyA = pawnParsed ? pawnStructureKey(pawnA) : 0;
    const bool pawnKeyGood = pawnParsed && pawnKeyA == pawnStructureKey(pawnB) &&
                             pawnKeyA != pawnStructureKey(pawnC);
    ok &= pawnKeyGood;
    std::printf("%s pawn key ignores non-pawn pieces and detects pawn changes\n", pawnKeyGood ? "OK  " : "FAIL");

    Searcher correction;
    correction.clear();
    if (pawnParsed) correction.updatePawnCorrection(pawnKeyA, 48, 4);
    const bool correctionGood = pawnParsed && correction.pawnCorrectionValue(pawnKeyA) > 0 &&
                                correction.pawnCorrectionValue(pawnStructureKey(pawnC)) == 0;
    ok &= correctionGood;
    std::printf("%s pawn correction learns by matching pawn structure\n", correctionGood ? "OK  " : "FAIL");

    const bool pieceKeyGood = pawnParsed && piecePlacementKey(pawnA) == piecePlacementKey(pawnC) &&
                              piecePlacementKey(pawnA) != piecePlacementKey(pawnB);
    ok &= pieceKeyGood;
    std::printf("%s piece key ignores pawns and detects piece placement changes\n", pieceKeyGood ? "OK  " : "FAIL");

    correction.clear();
    if (pawnParsed) correction.updatePawnCorrection(pawnKeyA, 48, 4);
    Searcher horizon;
    horizon.clear();
    horizon.keyCount = 1;
    if (pawnParsed) {
        horizon.keyStack[0] = pawnA.key;
        horizon.updatePawnCorrection(pawnKeyA, 48, 4);
    }
    horizon.pieceStack[MAX_PLY - 1] = NO_PIECE;
    const int horizonRaw = pawnParsed ? evaluate(pawnA) : 0;
    const int horizonExpected = pawnParsed ? horizon.correctedEval(pawnA) : 0;
    const int horizonScore = pawnParsed ? horizon.negamax(pawnA, 1, -INF, INF, MAX_PLY - 1, false) : 12345;
    const bool horizonCorrectionGood = pawnParsed && horizonExpected > horizonRaw && horizonScore == horizonExpected;
    ok &= horizonCorrectionGood;
    std::printf("%s maximum-ply fallback uses corrected evaluation\n", horizonCorrectionGood ? "OK  " : "FAIL");

    const int rawCorrectionEval = pawnParsed ? evaluate(pawnA) : 0;
    correction.clear();
    if (pawnParsed) correction.updatePawnCorrection(pawnKeyA, 48, 4);
    const bool correctedEvalGood = pawnParsed && correction.correctedEval(pawnA) > rawCorrectionEval;
    ok &= correctedEvalGood;
    std::printf("%s corrected evaluation combines learned pawn and piece terms\n", correctedEvalGood ? "OK  " : "FAIL");

    correction.clear();
    if (pawnParsed) correction.updatePieceCorrection(piecePlacementKey(pawnA), 48, 4);
    const bool pieceCorrectionGood = pawnParsed &&
        correction.pieceCorrectionValue(piecePlacementKey(pawnC)) > 0 &&
        correction.pieceCorrectionValue(piecePlacementKey(pawnB)) == 0;
    ok &= pieceCorrectionGood;
    std::printf("%s piece correction learns by matching piece placement\n", pieceCorrectionGood ? "OK  " : "FAIL");

    Position passerNear, passerFar;
    const bool passerParsed =
        setFen(passerNear, "4k3/8/4P3/8/8/8/8/K7 w - - 0 1") &&
        setFen(passerFar, "k7/8/4P3/8/8/8/8/K7 w - - 0 1");
    const bool passerRaceGood = passerParsed && evaluate(passerFar) > evaluate(passerNear);
    ok &= passerRaceGood;
    std::printf("%s passed-pawn race values a distant defending king\n", passerRaceGood ? "OK  " : "FAIL");

    Position rookBehind, rookAhead;
    const bool rookParsed =
        setFen(rookBehind, "7k/8/8/8/4P3/8/4R3/K7 w - - 0 1") &&
        setFen(rookAhead, "7k/4R3/8/8/4P3/8/8/K7 w - - 0 1");
    const bool rookEndgameGood = rookParsed &&
        rookBehindPassedPawnBonus(rookBehind, WHITE, 12) == 14 &&
        rookBehindPassedPawnBonus(rookAhead, WHITE, 52) == 0;
    ok &= rookEndgameGood;
    std::printf("%s rook-behind-passed-pawn feature detects only the rook behind\n", rookEndgameGood ? "OK  " : "FAIL");

    ttClear();
    std::printf(ok ? "search suite: ALL PASSED\n" : "search suite: FAILED\n");
    return ok;
}

static std::vector<Searcher*> searchers;

static uint64_t allNodes() {
    uint64_t n = searchers[0]->nodes;
    for (size_t t = 1; t < searchers.size() && t < (size_t)numThreads; t++)
        n += searchers[t]->sharedNodes.load(std::memory_order_relaxed);
    return n;
}
static void checkLimits() {
    if (nodeLimit && allNodes() >= nodeLimit) abortSearch = true;
    else if (hardMs > 0 && elapsedMs() >= hardMs) abortSearch = true;
}
static void ensureSearchers() {
    while ((int)searchers.size() < numThreads) {
        Searcher* s = new Searcher();
        s->id = (int)searchers.size();
        s->clear();
        searchers.push_back(s);
    }
}
static void clearAllSearchers() {
    for (Searcher* s : searchers) s->clear();
}

static bool syzygyProbeRoot(const Position& p, Move& bestMove, int& score, unsigned& dtz, bool& terminal) {
    bestMove = 0;
    score = 0;
    dtz = 0;
    terminal = false;

    if (!syzygyReady.load(std::memory_order_acquire) || p.castle != 0 || p.halfmove >= 100)
        return false;

    const unsigned pieces = (unsigned)popcnt(occAll(p));
    if (pieces > TB_LARGEST || pieces < 2)
        return false;

    const unsigned result = tb_probe_root(
        p.occ[WHITE], p.occ[BLACK],
        p.bb[KING] | p.bb[6 + KING],
        p.bb[QUEEN] | p.bb[6 + QUEEN],
        p.bb[ROOK] | p.bb[6 + ROOK],
        p.bb[BISHOP] | p.bb[6 + BISHOP],
        p.bb[KNIGHT] | p.bb[6 + KNIGHT],
        p.bb[PAWN] | p.bb[6 + PAWN],
        (unsigned)p.halfmove, 0, p.ep < 0 ? 0u : (unsigned)p.ep, p.side == WHITE,
        nullptr
    );
    if (result == TB_RESULT_FAILED)
        return false;
    if (result == TB_RESULT_CHECKMATE || result == TB_RESULT_STALEMATE) {
        terminal = true;
        score = result == TB_RESULT_CHECKMATE ? -MATE : 0;
        return true;
    }

    if (!syzygyWdlToScore(TB_GET_WDL(result), 0, score))
        return false;

    int promotion = 0;
    switch (TB_GET_PROMOTES(result)) {
        case TB_PROMOTES_NONE: promotion = 0; break;
        case TB_PROMOTES_QUEEN: promotion = QUEEN; break;
        case TB_PROMOTES_ROOK: promotion = ROOK; break;
        case TB_PROMOTES_BISHOP: promotion = BISHOP; break;
        case TB_PROMOTES_KNIGHT: promotion = KNIGHT; break;
        default: return false;
    }

    const int from = (int)TB_GET_FROM(result);
    const int to = (int)TB_GET_TO(result);
    const bool enPassant = TB_GET_EP(result) != 0;
    MoveList legal;
    Position copy = p;
    genLegal(copy, legal);
    for (int i = 0; i < legal.count; ++i) {
        const Move m = legal.moves[i];
        if (mFrom(m) == from && mTo(m) == to && mPromo(m) == promotion &&
            (((mFlags(m) & F_EP) != 0) == enPassant)) {
            bestMove = m;
            dtz = TB_GET_DTZ(result);
            return true;
        }
    }
    return false;
}

static Move runSearch(const Position& root, const Limits& lim) {
    startTime = Clock::now();
    nodeLimit = lim.nodes;
    ttAge = (uint8_t)((ttAge + 1) & 63);
    ensureSearchers();

    // Time management
    softMs = hardMs = 0;
    fixedTime = false;
    timedSearch = !lim.infinite && lim.depth == 0 && lim.nodes == 0;
    if (lim.movetime > 0) {
        softMs = hardMs = std::max<int64_t>(1, lim.movetime - moveOverhead);
        fixedTime = true;
    } else if (timedSearch) {
        const int64_t myTime = root.side == WHITE ? lim.wtime : lim.btime;
        const int64_t myInc = root.side == WHITE ? lim.winc : lim.binc;
        if (myTime >= 0) {
            const int mtg = lim.movestogo > 0 ? std::min(lim.movestogo, 50) : 40;
            const int64_t avail = std::max<int64_t>(1, myTime - moveOverhead);
            const int64_t opt = std::min<int64_t>(avail / mtg + myInc * 3 / 4, avail / 4);
            hardMs = std::max<int64_t>(1, std::min(opt * 3, avail * 3 / 10));
            softMs = std::max<int64_t>(1, std::min(opt, hardMs));
        }
    }

    Move tablebaseMove = 0;
    int tablebaseScore = 0;
    unsigned tablebaseDtz = 0;
    bool tablebaseTerminal = false;
    if (syzygyProbeRoot(root, tablebaseMove, tablebaseScore, tablebaseDtz, tablebaseTerminal)) {
        if (!quietMode) {
            if (tablebaseTerminal) {
                std::printf("info string Syzygy root hit: terminal position (score %d)\n", tablebaseScore);
            } else {
                const unsigned wdl = tablebaseScore > 0 ? TB_WIN : tablebaseScore < 0 ? TB_LOSS : TB_DRAW;
                const char* label = wdl == TB_WIN ? "win" : wdl == TB_LOSS ? "loss" : "draw";
                std::printf("info string Syzygy root hit: WDL %s, DTZ %u\n", label, tablebaseDtz);
            }
            std::fflush(stdout);
        }
        return tablebaseMove;
    }

    MoveList legalMoves;
    Position rootPosition = root;
    genLegal(rootPosition, legalMoves);
    if (legalMoves.count == 0) return 0;
    Move best = legalMoves.moves[0];
    if (legalMoves.count == 1 && softMs > 0) return best;  // forced move

    const int maxDepth = lim.depth > 0 ? std::min(lim.depth, MAX_PLY - 2) : MAX_PLY - 2;
    std::vector<std::thread> helpers;
    for (int t = 1; t < numThreads; t++)
        helpers.emplace_back([t, &root, maxDepth, best]() { searchers[t]->iterate(root, maxDepth, false, best); });
    best = searchers[0]->iterate(root, maxDepth, true, best);
    abortSearch = true;  // the main thread is done: stop the helpers
    for (std::thread& h : helpers) h.join();
    return best;
}

// ----------------------------------------------------------------------------
//  UCI
// ----------------------------------------------------------------------------
static Position rootPos;
static std::thread searchThread;

static void stopAndJoin() {
    stopFlag = true;
    abortSearch = true;
    if (searchThread.joinable()) searchThread.join();
}

static void startSearch(const Position& p, const Limits& lim) {
    stopAndJoin();
    stopFlag = false;
    abortSearch = false;
    searchThread = std::thread([p, lim]() {
        Move best = runSearch(p, lim);
        if (lim.infinite)
            while (!stopFlag.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::printf("bestmove %s\n", best ? moveToStr(best).c_str() : "0000");
        std::fflush(stdout);
    });
}

static void setPosition(std::istringstream& is) {
    std::string tok;
    is >> tok;
    Position p;
    if (tok == "startpos") {
        setFen(p, START_FEN);
        is >> tok;  // "moves" or end
    } else if (tok == "fen") {
        std::string fen;
        while (is >> tok && tok != "moves") fen += tok + " ";
        if (!setFen(p, fen)) return;
    } else {
        return;
    }
    gameKeys.assign(1, p.key);
    if (tok == "moves") {
        while (is >> tok) {
            Move m = parseMove(p, tok);
            if (!m) break;
            makeMove(p, m);
            gameKeys.push_back(p.key);
            if (p.halfmove == 0) gameKeys.assign(1, p.key);  // irreversible move: older positions can never repeat
        }
    }
    rootPos = p;
}


// Colour-flipped copy of a position (used to test that the evaluation is symmetric)
static Position mirrorPos(const Position& p) {
    Position q;
    std::memset(&q, 0, sizeof(q));
    for (int i = 0; i < 64; i++) q.board[i] = NO_PIECE;
    for (int sq = 0; sq < 64; sq++) {
        int pc = p.board[sq];
        if (pc == NO_PIECE) continue;
        putPiece(q, pc < 6 ? pc + 6 : pc - 6, sq ^ 56);
    }
    q.side = p.side ^ 1;
    q.castle = ((p.castle & 3) << 2) | ((p.castle >> 2) & 3);
    q.ep = p.ep == -1 ? -1 : (p.ep ^ 56);
    q.halfmove = p.halfmove;
    q.fullmove = p.fullmove;
    q.key = computeKey(q);
    return q;
}

static int evalSymmetryTest() {
    int bad = 0, total = 0;
    for (int g = 0; g < 400; g++) {
        Position p;
        setFen(p, START_FEN);
        for (int ply = 0; ply < 120; ply++) {
            MoveList ml;
            genLegal(p, ml);
            if (!ml.count) break;
            Position m = mirrorPos(p);
            total++;
            if (evaluate(p) != evaluate(m)) {
                if (bad++ < 3) std::printf("MISMATCH %d vs %d  %s\n", evaluate(p), evaluate(m), getFen(p).c_str());
            }
            makeMove(p, ml.moves[rnd() % ml.count]);
        }
    }
    std::printf("evaluation symmetry: %d mismatches in %d positions\n", bad, total);
    return bad;
}

static void printBoard(const Position& p) {
    for (int r = 7; r >= 0; r--) {
        std::printf("%d ", r + 1);
        for (int f = 0; f < 8; f++) {
            int pc = p.board[r * 8 + f];
            std::printf(" %c", pc == NO_PIECE ? '.' : "PNBRQKpnbrqk"[pc]);
        }
        std::printf("\n");
    }
    std::printf("   a b c d e f g h\nFEN: %s\nKey: %016llx\nIn check: %s\n", getFen(p).c_str(), (unsigned long long)p.key, isInCheck(p) ? "yes" : "no");
    std::fflush(stdout);
}

static const char* BENCH_FENS[] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
    "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
    "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
    "r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 0 9",
    "8/8/4k3/8/2p5/2P1K3/8/8 w - - 0 1",
};

static void bench(int depth) {
    quietMode = true;
    const int savedThreads = numThreads;
    numThreads = 1;
    ensureSearchers();
    uint64_t total = 0;
    auto t0 = Clock::now();
    for (const char* fen : BENCH_FENS) {
        Position p;
        setFen(p, fen);
        gameKeys.assign(1, p.key);
        ttClear();
        clearAllSearchers();
        stopFlag = false;
        abortSearch = false;
        Limits lim;
        lim.depth = depth;
        runSearch(p, lim);
        total += searchers[0]->nodes;
    }
    numThreads = savedThreads;
    quietMode = false;
    int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    std::printf("Nodes searched: %llu\nTime (ms): %lld\nNodes/second: %llu\n", (unsigned long long)total, (long long)ms,
                (unsigned long long)(ms > 0 ? total * 1000 / ms : total));
    std::fflush(stdout);
}

// returns false when the engine should exit
static bool handleCommand(const std::string& line) {
    std::istringstream is(line);
    std::string cmd;
    if (!(is >> cmd)) return true;

    if (cmd == "uci") {
        std::printf("id name %s %s\nid author CAT ZERO developers\n", ENGINE_NAME, ENGINE_VERSION);
        std::printf("option name Hash type spin default 16 min 1 max 2048\n");
        std::printf("option name Move Overhead type spin default 50 min 0 max 5000\n");
        std::printf("option name Threads type spin default 1 min 1 max 64\n");
        std::printf("option name SyzygyPath type string default <empty>\n");
        std::printf("option name Clear Hash type button\n");
        std::printf("uciok\n");
    } else if (cmd == "isready") {
        std::printf("readyok\n");
    } else if (cmd == "ucinewgame") {
        stopAndJoin();
        ttClear();
        clearAllSearchers();
        setFen(rootPos, START_FEN);
        gameKeys.assign(1, rootPos.key);
    } else if (cmd == "setoption") {
        std::string tok, name, value;
        is >> tok;  // "name"
        while (is >> tok && tok != "value") name += (name.empty() ? "" : " ") + tok;
        while (is >> tok) value += (value.empty() ? "" : " ") + tok;
        if (name == "Hash") {
            stopAndJoin();
            ttResize((size_t)std::max(1, std::atoi(value.c_str())));
        } else if (name == "Move Overhead") {
            moveOverhead = std::max(0, std::atoi(value.c_str()));
        } else if (name == "Threads") {
            stopAndJoin();
            numThreads = std::max(1, std::min(64, std::atoi(value.c_str())));
        } else if (name == "SyzygyPath") {
            stopAndJoin();
            tb_free();
            syzygyReady.store(false, std::memory_order_release);
            if (value.empty() || value == "<empty>") {
                std::printf("info string Syzygy disabled\n");
            } else if (tb_init(value.c_str())) {
                if (TB_LARGEST >= 2) {
                    syzygyReady.store(true, std::memory_order_release);
                    std::printf("info string Syzygy ready: up to %u pieces\n", TB_LARGEST);
                } else {
                    std::printf("info string Syzygy: no usable tablebase files found; normal search remains active\n");
                }
            } else {
                std::printf("info string Syzygy initialization failed; normal search remains active\n");
            }
        } else if (name == "Clear Hash") {
            stopAndJoin();
            ttClear();
        }
    } else if (cmd == "position") {
        stopAndJoin();
        setPosition(is);
    } else if (cmd == "go") {
        Limits lim;
        std::string tok;
        bool isPerft = false;
        int perftDepth = 0;
        while (is >> tok) {
            if (tok == "wtime") { is >> lim.wtime; lim.wtime = std::max<int64_t>(0, lim.wtime); }
            else if (tok == "btime") { is >> lim.btime; lim.btime = std::max<int64_t>(0, lim.btime); }
            else if (tok == "winc") { is >> lim.winc; lim.winc = std::max<int64_t>(0, lim.winc); }
            else if (tok == "binc") { is >> lim.binc; lim.binc = std::max<int64_t>(0, lim.binc); }
            else if (tok == "movestogo") { is >> lim.movestogo; lim.movestogo = std::max(0, lim.movestogo); }
            else if (tok == "movetime") { is >> lim.movetime; if (lim.movetime <= 0) lim.movetime = 1; }
            else if (tok == "depth") is >> lim.depth;
            else if (tok == "nodes") is >> lim.nodes;
            else if (tok == "infinite") lim.infinite = true;
            else if (tok == "perft") {
                isPerft = true;
                is >> perftDepth;
            }
        }
        if (isPerft) {
            stopAndJoin();
            auto t0 = Clock::now();
            MoveList ml;
            genLegal(rootPos, ml);
            U64 total = 0;
            for (int i = 0; i < ml.count; i++) {
                U64 n = 0;
                {
                    ScopedMove made(rootPos, ml.moves[i]);
                    n = perftDepth <= 1 ? 1 : perft(rootPos, perftDepth - 1);
                }
                total += n;
                std::printf("%s: %llu\n", moveToStr(ml.moves[i]).c_str(), (unsigned long long)n);
            }
            int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
            std::printf("\nNodes searched: %llu\nTime (ms): %lld\n", (unsigned long long)total, (long long)ms);
        } else {
            startSearch(rootPos, lim);
        }
    } else if (cmd == "stop") {
        stopAndJoin();
    } else if (cmd == "quit") {
        stopAndJoin();
        return false;
    } else if (cmd == "d") {
        printBoard(rootPos);
    } else if (cmd == "evalsym") {
        if (evalSymmetryTest() != 0) {
            std::fflush(stdout);
            std::exit(1);
        }
    } else if (cmd == "searchsuite") {
        if (!searchSuite()) {
            std::fflush(stdout);
            std::exit(1);
        }
    } else if (cmd == "eval") {
        std::printf("static eval (side to move): %d cp\n", evaluate(rootPos));
    } else if (cmd == "perft") {
        int d = 1;
        is >> d;
        auto t0 = Clock::now();
        U64 n = perft(rootPos, std::max(1, d));
        int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
        std::printf("perft(%d) = %llu  (%lld ms)\n", d, (unsigned long long)n, (long long)ms);
    } else if (cmd == "perftsuite") {
        if (!perftSuite()) {
            std::fflush(stdout);
            std::exit(1);
        }
    } else if (cmd == "bench") {
        int d = 9;
        is >> d;
        bench(d);
    }
    std::fflush(stdout);
    return true;
}

int main(int argc, char** argv) {
    initTables();
    initMagics();
    initEvalTables();
    kpk::init();
    initSearch();
    ttResize(16);
    setFen(rootPos, START_FEN);
    gameKeys.assign(1, rootPos.key);

    if (argc > 1) {  // run a single command given on the command line, e.g. ./cat-zero bench
        std::string line;
        for (int i = 1; i < argc; i++) line += std::string(i > 1 ? " " : "") + argv[i];
        handleCommand(line);
        stopAndJoin();
        return 0;
    }

    std::string line;
    while (std::getline(std::cin, line))
        if (!handleCommand(line)) return 0;
    stopAndJoin();
    return 0;
}
