#include "kiln/work/Data.h"

#include <bit>
#include <map>
#include <mutex>
#include <stdexcept>
#include <type_traits>

namespace kiln::work {

    namespace {
        // Data_.kt's format, version 1: java.io.DataOutputStream (big-endian), strings in its
        // modified UTF-8 (writeUTF).
        constexpr std::uint8_t kTypeNull = 0, kTypeBoolean = 1, kTypeByte = 2, kTypeInteger = 3, kTypeLong = 4, kTypeFloat = 5,
                               kTypeDouble = 6, kTypeString = 7, kTypeBooleanArray = 8, kTypeByteArray = 9, kTypeIntegerArray = 10,
                               kTypeLongArray = 11, kTypeFloatArray = 12, kTypeDoubleArray = 13, kTypeStringArray = 14;
        constexpr std::uint16_t kStreamMagic = 0xabef, kStreamVersion = 1;
        // A null element of a string array (NULL_STRING_V1).
        constexpr std::string_view kNullStringV1 = "androidx.work.Data-95ed6082-b8e9-46e8-a73f-ff56f00f5d9d";

        // UTF-8 to UTF-16 code units; a malformed byte is U+FFFD.
        std::u16string ToUtf16(std::string_view s) {
            std::u16string out;
            for (std::size_t i = 0; i < s.size();) {
                auto b = std::uint8_t(s[i]);
                std::uint32_t cp = 0xFFFD;
                std::size_t n = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
                if (n == 1) {
                    cp = b;
                } else if (n != 0 && i + n <= s.size()) {
                    cp = b & (0x7F >> n);
                    bool ok = true;
                    for (std::size_t k = 1; k < n; ++k) {
                        auto c = std::uint8_t(s[i + k]);
                        if ((c >> 6) != 2) { ok = false; break; }
                        cp = (cp << 6) | (c & 0x3F);
                    }
                    if (!ok) { cp = 0xFFFD; n = 1; }
                } else {
                    n = 1;
                }
                i += n;
                if (cp >= 0x10000) {
                    cp -= 0x10000;
                    out.push_back(char16_t(0xD800 + (cp >> 10)));
                    out.push_back(char16_t(0xDC00 + (cp & 0x3FF)));
                } else {
                    out.push_back(char16_t(cp));
                }
            }
            return out;
        }
        void AppendUtf8(std::string& out, std::uint32_t cp) {
            if (cp < 0x80) {
                out.push_back(char(cp));
            } else if (cp < 0x800) {
                out.push_back(char(0xC0 | (cp >> 6)));
                out.push_back(char(0x80 | (cp & 0x3F)));
            } else if (cp < 0x10000) {
                out.push_back(char(0xE0 | (cp >> 12)));
                out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(char(0x80 | (cp & 0x3F)));
            } else {
                out.push_back(char(0xF0 | (cp >> 18)));
                out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(char(0x80 | (cp & 0x3F)));
            }
        }

        struct TooLarge {};
        // The stream ended early (EOFException).
        struct Eof {};

        class Out {
        public:
            void U8(std::uint8_t v) {
                m_Bytes.push_back(v);
                if (m_Bytes.size() > Data::kMaxDataBytes) throw TooLarge{};
            }
            void U16(std::uint16_t v) { Be(v); }
            void I32(std::int32_t v) { Be(std::uint32_t(v)); }
            void I64(std::int64_t v) { Be(std::uint64_t(v)); }
            void F32(float v) { Be(std::bit_cast<std::uint32_t>(v)); }
            void F64(double v) { Be(std::bit_cast<std::uint64_t>(v)); }
            // writeUTF: a u16 byte count, then each UTF-16 unit as 1-3 bytes (U+0000 as two).
            void Utf(std::string_view s) {
                std::u16string u = ToUtf16(s);
                std::size_t n = 0;
                for (char16_t c : u) n += (c >= 1 && c <= 0x7F) ? 1 : c <= 0x7FF ? 2 : 3;
                if (n > 0xFFFF) throw TooLarge{};   // UTFDataFormatException; past the limit anyway
                U16(std::uint16_t(n));
                for (char16_t c : u) {
                    if (c >= 1 && c <= 0x7F) {
                        U8(std::uint8_t(c));
                    } else if (c <= 0x7FF) {
                        U8(std::uint8_t(0xC0 | ((c >> 6) & 0x1F)));
                        U8(std::uint8_t(0x80 | (c & 0x3F)));
                    } else {
                        U8(std::uint8_t(0xE0 | ((c >> 12) & 0x0F)));
                        U8(std::uint8_t(0x80 | ((c >> 6) & 0x3F)));
                        U8(std::uint8_t(0x80 | (c & 0x3F)));
                    }
                }
            }
            std::vector<std::uint8_t> Take() { return std::move(m_Bytes); }

        private:
            template<typename U>
            void Be(U v) {
                for (int i = int(sizeof(U)) - 1; i >= 0; --i) U8(std::uint8_t(v >> (8 * i)));
            }
            std::vector<std::uint8_t> m_Bytes;
        };

        class In {
        public:
            explicit In(std::span<const std::uint8_t> b) : m_B(b) {}
            std::uint8_t U8() {
                if (m_P >= m_B.size()) throw Eof{};
                return m_B[m_P++];
            }
            std::uint16_t U16() { return Be<std::uint16_t>(); }
            std::int32_t I32() { return std::int32_t(Be<std::uint32_t>()); }
            std::int64_t I64() { return std::int64_t(Be<std::uint64_t>()); }
            float F32() { return std::bit_cast<float>(Be<std::uint32_t>()); }
            double F64() { return std::bit_cast<double>(Be<std::uint64_t>()); }
            // readUTF, joining surrogate pairs back into UTF-8.
            std::string Utf() {
                std::size_t n = U16(), end = m_P + n;
                if (end > m_B.size()) throw Eof{};
                std::u16string u;
                while (m_P < end) {
                    std::uint8_t a = U8();
                    if (a < 0x80) {
                        u.push_back(a);
                    } else if ((a >> 5) == 6) {
                        u.push_back(char16_t(((a & 0x1F) << 6) | (U8() & 0x3F)));
                    } else if ((a >> 4) == 14) {
                        std::uint8_t b = U8(), c = U8();
                        u.push_back(char16_t(((a & 0x0F) << 12) | ((b & 0x3F) << 6) | (c & 0x3F)));
                    } else {
                        throw std::runtime_error("work: malformed modified UTF-8 in Data");
                    }
                }
                std::string out;
                for (std::size_t i = 0; i < u.size(); ++i) {
                    std::uint32_t c = u[i];
                    if (c >= 0xD800 && c < 0xDC00 && i + 1 < u.size() && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000)
                        c = 0x10000 + ((c - 0xD800) << 10) + (u[++i] - 0xDC00);
                    else if (c >= 0xD800 && c < 0xE000)
                        c = 0xFFFD;
                    AppendUtf8(out, c);
                }
                return out;
            }
            // An element count; each element takes at least one byte.
            std::size_t Count() {
                std::int32_t n = I32();
                if (n < 0 || std::size_t(n) > m_B.size() - m_P) throw Eof{};
                return std::size_t(n);
            }

        private:
            template<typename U>
            U Be() {
                U v = 0;
                for (std::size_t i = 0; i < sizeof(U); ++i) v = U((v << 8) | U8());
                return v;
            }
            std::span<const std::uint8_t> m_B;
            std::size_t m_P = 0;
        };

        void WriteValue(Out& o, const Data::Value& value) {
            std::visit([&](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                auto array = [&](std::uint8_t type, const auto& a, auto&& each) {
                    o.U8(type);
                    o.I32(std::int32_t(a.size()));
                    for (const auto& e : a) each(e);
                };
                if constexpr (std::is_same_v<T, std::monostate>) o.U8(kTypeNull);
                else if constexpr (std::is_same_v<T, bool>) { o.U8(kTypeBoolean); o.U8(v ? 1 : 0); }
                else if constexpr (std::is_same_v<T, std::int8_t>) { o.U8(kTypeByte); o.U8(std::uint8_t(v)); }
                else if constexpr (std::is_same_v<T, std::int32_t>) { o.U8(kTypeInteger); o.I32(v); }
                else if constexpr (std::is_same_v<T, std::int64_t>) { o.U8(kTypeLong); o.I64(v); }
                else if constexpr (std::is_same_v<T, float>) { o.U8(kTypeFloat); o.F32(v); }
                else if constexpr (std::is_same_v<T, double>) { o.U8(kTypeDouble); o.F64(v); }
                else if constexpr (std::is_same_v<T, std::string>) { o.U8(kTypeString); o.Utf(v); }
                else if constexpr (std::is_same_v<T, std::vector<bool>>) array(kTypeBooleanArray, v, [&](bool e) { o.U8(e ? 1 : 0); });
                else if constexpr (std::is_same_v<T, std::vector<std::int8_t>>) array(kTypeByteArray, v, [&](std::int8_t e) { o.U8(std::uint8_t(e)); });
                else if constexpr (std::is_same_v<T, std::vector<std::int32_t>>) array(kTypeIntegerArray, v, [&](std::int32_t e) { o.I32(e); });
                else if constexpr (std::is_same_v<T, std::vector<std::int64_t>>) array(kTypeLongArray, v, [&](std::int64_t e) { o.I64(e); });
                else if constexpr (std::is_same_v<T, std::vector<float>>) array(kTypeFloatArray, v, [&](float e) { o.F32(e); });
                else if constexpr (std::is_same_v<T, std::vector<double>>) array(kTypeDoubleArray, v, [&](double e) { o.F64(e); });
                else array(kTypeStringArray, v, [&](const std::optional<std::string>& e) { o.Utf(e ? std::string_view(*e) : kNullStringV1); });
            }, value);
        }

        Data::Value ReadValue(In& in, std::uint8_t type) {
            auto array = [&]<typename E>(auto&& read) {
                std::vector<E> a(in.Count());
                for (std::size_t i = 0; i < a.size(); ++i) a[i] = read();
                return Data::Value(std::move(a));
            };
            switch (type) {
                case kTypeNull: return std::monostate{};
                case kTypeBoolean: return in.U8() != 0;
                case kTypeByte: return std::int8_t(in.U8());
                case kTypeInteger: return in.I32();
                case kTypeLong: return in.I64();
                case kTypeFloat: return in.F32();
                case kTypeDouble: return in.F64();
                case kTypeString: return in.Utf();
                case kTypeBooleanArray: return array.operator()<bool>([&] { return in.U8() != 0; });
                case kTypeByteArray: return array.operator()<std::int8_t>([&] { return std::int8_t(in.U8()); });
                case kTypeIntegerArray: return array.operator()<std::int32_t>([&] { return in.I32(); });
                case kTypeLongArray: return array.operator()<std::int64_t>([&] { return in.I64(); });
                case kTypeFloatArray: return array.operator()<float>([&] { return in.F32(); });
                case kTypeDoubleArray: return array.operator()<double>([&] { return in.F64(); });
                case kTypeStringArray:
                    return array.operator()<std::optional<std::string>>([&]() -> std::optional<std::string> {
                        std::string s = in.Utf();
                        if (s == kNullStringV1) return std::nullopt;
                        return s;
                    });
                default: throw std::runtime_error("work: an unsupported type in Data");
            }
        }

        std::vector<std::uint8_t> Serialize(const Data::Map& values) {
            try {
                Out o;
                o.U16(kStreamMagic);
                o.U16(kStreamVersion);
                o.I32(std::int32_t(values.size()));
                for (const auto& [key, value] : values) {
                    WriteValue(o, value);
                    o.Utf(key);
                }
                return o.Take();
            } catch (TooLarge) {
                throw std::length_error("work: Data cannot occupy more than 10240 bytes when serialized");
            }
        }

        std::mutex& MergerMutex() {
            static std::mutex m;
            return m;
        }
        std::map<std::string, InputMerger, std::less<>>& Mergers() {
            static std::map<std::string, InputMerger, std::less<>> m;
            return m;
        }
    }

    Data Data::Builder::Build() const {
        Data d;
        d.m_Values = m_Values;
        (void)Serialize(d.m_Values);   // too large: throws here rather than later
        return d;
    }

    std::vector<std::uint8_t> Data::ToByteArray() const { return Serialize(m_Values); }

    Data Data::FromByteArray(std::span<const std::uint8_t> bytes) {
        if (bytes.size() > kMaxDataBytes) throw std::length_error("work: Data cannot occupy more than 10240 bytes when serialized");
        Data d;
        if (bytes.empty()) return d;
        In in(bytes);
        try {
            if (in.U16() != kStreamMagic) throw std::runtime_error("work: not Data's format (a magic number that does not match)");
            if (in.U16() != kStreamVersion) throw std::runtime_error("work: an unsupported Data version");
            for (std::int32_t i = 0, n = in.I32(); i < n; ++i) {
                std::uint8_t type = in.U8();
                Value v = ReadValue(in, type);
                std::string key = in.Utf();
                d.m_Values.insert_or_assign(std::move(key), std::move(v));
            }
        } catch (Eof) {
            // The values read so far.
        }
        return d;
    }

    Data WorkDataOf(std::initializer_list<std::pair<std::string, Data::Value>> pairs) {
        Data::Builder b;
        for (const auto& [k, v] : pairs) b.Put(k, v);
        return b.Build();
    }

    Data OverwritingInputMerger(const std::vector<Data>& inputs) {
        Data::Builder b;
        for (const Data& d : inputs) b.PutAll(d);
        return b.Build();
    }

    namespace {
        // The array type a value joins (a scalar's array; an array's own; null: strings).
        std::size_t ArrayIndexFor(const Data::Value& v) {
            switch (v.index()) {
                case 0: return 14;
                case 1: case 2: case 3: case 4: case 5: case 6: case 7: return v.index() + 7;
                default: return v.index();
            }
        }
        // v as a one-element array (a scalar), or itself (an array).
        Data::Value AsArray(const Data::Value& v) {
            return std::visit([](const auto& x) -> Data::Value {
                using T = std::decay_t<decltype(x)>;
                if constexpr (std::is_same_v<T, std::monostate>) return Data::StringArray{ std::nullopt };
                else if constexpr (std::is_same_v<T, std::string>) return Data::StringArray{ x };
                else if constexpr (std::is_arithmetic_v<T>) return std::vector<T>{ x };
                else return x;
            }, v);
        }
    }

    Data ArrayCreatingInputMerger(const std::vector<Data>& inputs) {
        Data::Map merged;
        for (const Data& d : inputs) {
            for (const auto& [key, value] : d.KeyValueMap()) {
                auto it = merged.find(key);
                if (it == merged.end()) {
                    merged.emplace(key, AsArray(value));
                    continue;
                }
                // The merged value is always an array; a value joins it when it is of the array's
                // type (concatenated) or of its element type (appended).
                if (it->second.index() != ArrayIndexFor(value)) throw std::invalid_argument("work: ArrayCreatingInputMerger: values of different types for " + key);
                Data::Value add = AsArray(value);
                std::visit([&](auto& existing) {
                    using A = std::decay_t<decltype(existing)>;
                    if constexpr (!std::is_same_v<A, std::string> && requires { typename A::value_type; }) {
                        const A& tail = std::get<A>(add);
                        existing.insert(existing.end(), tail.begin(), tail.end());
                    }
                }, it->second);
            }
        }
        Data::Builder b;
        b.PutAll(merged);
        return b.Build();
    }

    void RegisterInputMerger(std::string name, InputMerger merger) {
        std::lock_guard lock(MergerMutex());
        Mergers()[std::move(name)] = std::move(merger);
    }

    Data detail::MergeInputs(std::string_view name, const std::vector<Data>& inputs) {
        if (name.empty() || name == kOverwritingInputMerger) return OverwritingInputMerger(inputs);
        if (name == kArrayCreatingInputMerger) return ArrayCreatingInputMerger(inputs);
        InputMerger merger;
        {
            std::lock_guard lock(MergerMutex());
            auto it = Mergers().find(name);
            if (it != Mergers().end()) merger = it->second;
        }
        if (!merger) throw std::invalid_argument("work: no input merger named " + std::string(name));
        return merger(inputs);
    }

}
