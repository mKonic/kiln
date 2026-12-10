#pragma once

// A work's input and output: a small map of typed values (androidx.work's Data), and the input
// mergers that combine the outputs of a work's prerequisites into its input.
//
//   kiln::work::Data in = kiln::work::WorkDataOf({ { "url", url }, { "retries", 3 } });
//   std::optional<std::string> url = in.GetString("url");
//   int retries = in.GetInt("retries", 0);
//
// Values are booleans, bytes, 32- and 64-bit integers, floats, doubles, strings (or null), and
// arrays of each. A getter answers its default (or nullopt) when the key holds another type.
// Serialized, Data holds at most kMaxDataBytes; Build throws past it. ToByteArray writes
// WorkManager's own format (version 1), so bytes from either side read on the other.

#include <kiln/Function.h>

#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace kiln::work {

    class Data {
    public:
        using StringArray = std::vector<std::optional<std::string>>;
        // std::monostate: null (a putString of null).
        using Value = std::variant<std::monostate, bool, std::int8_t, std::int32_t, std::int64_t, float, double, std::string,
                                   std::vector<bool>, std::vector<std::int8_t>, std::vector<std::int32_t>, std::vector<std::int64_t>,
                                   std::vector<float>, std::vector<double>, StringArray>;
        using Map = std::map<std::string, Value, std::less<>>;

        static constexpr std::size_t kMaxDataBytes = 10 * 1024;

        Data() = default;

        class Builder {
        public:
            Builder& PutBoolean(std::string key, bool value) { return Put(std::move(key), value); }
            Builder& PutByte(std::string key, std::int8_t value) { return Put(std::move(key), value); }
            Builder& PutInt(std::string key, std::int32_t value) { return Put(std::move(key), value); }
            Builder& PutLong(std::string key, std::int64_t value) { return Put(std::move(key), value); }
            Builder& PutFloat(std::string key, float value) { return Put(std::move(key), value); }
            Builder& PutDouble(std::string key, double value) { return Put(std::move(key), value); }
            Builder& PutString(std::string key, std::optional<std::string> value) {
                return value ? Put(std::move(key), std::move(*value)) : Put(std::move(key), std::monostate{});
            }
            Builder& PutBooleanArray(std::string key, std::vector<bool> value) { return Put(std::move(key), std::move(value)); }
            Builder& PutByteArray(std::string key, std::vector<std::int8_t> value) { return Put(std::move(key), std::move(value)); }
            Builder& PutIntArray(std::string key, std::vector<std::int32_t> value) { return Put(std::move(key), std::move(value)); }
            Builder& PutLongArray(std::string key, std::vector<std::int64_t> value) { return Put(std::move(key), std::move(value)); }
            Builder& PutFloatArray(std::string key, std::vector<float> value) { return Put(std::move(key), std::move(value)); }
            Builder& PutDoubleArray(std::string key, std::vector<double> value) { return Put(std::move(key), std::move(value)); }
            Builder& PutStringArray(std::string key, StringArray value) { return Put(std::move(key), std::move(value)); }
            Builder& Put(std::string key, Value value) {
                m_Values.insert_or_assign(std::move(key), std::move(value));
                return *this;
            }
            Builder& PutAll(const Data& data) { return PutAll(data.m_Values); }
            Builder& PutAll(const Map& values) {
                for (const auto& [k, v] : values) m_Values.insert_or_assign(k, v);
                return *this;
            }
            // Throws std::length_error when the serialized Data is over kMaxDataBytes.
            Data Build() const;

        private:
            Map m_Values;
        };

        bool GetBoolean(std::string_view key, bool defaultValue) const { return Get(key, defaultValue); }
        std::int8_t GetByte(std::string_view key, std::int8_t defaultValue) const { return Get(key, defaultValue); }
        std::int32_t GetInt(std::string_view key, std::int32_t defaultValue) const { return Get(key, defaultValue); }
        std::int64_t GetLong(std::string_view key, std::int64_t defaultValue) const { return Get(key, defaultValue); }
        float GetFloat(std::string_view key, float defaultValue) const { return Get(key, defaultValue); }
        double GetDouble(std::string_view key, double defaultValue) const { return Get(key, defaultValue); }
        std::optional<std::string> GetString(std::string_view key) const { return GetOptional<std::string>(key); }
        std::optional<std::vector<bool>> GetBooleanArray(std::string_view key) const { return GetOptional<std::vector<bool>>(key); }
        std::optional<std::vector<std::int8_t>> GetByteArray(std::string_view key) const { return GetOptional<std::vector<std::int8_t>>(key); }
        std::optional<std::vector<std::int32_t>> GetIntArray(std::string_view key) const { return GetOptional<std::vector<std::int32_t>>(key); }
        std::optional<std::vector<std::int64_t>> GetLongArray(std::string_view key) const { return GetOptional<std::vector<std::int64_t>>(key); }
        std::optional<std::vector<float>> GetFloatArray(std::string_view key) const { return GetOptional<std::vector<float>>(key); }
        std::optional<std::vector<double>> GetDoubleArray(std::string_view key) const { return GetOptional<std::vector<double>>(key); }
        std::optional<StringArray> GetNullableStringArray(std::string_view key) const { return GetOptional<StringArray>(key); }

        // Whether the key holds a value of type T (never for null).
        template<typename T>
        bool HasKeyWithValueOfType(std::string_view key) const {
            auto it = m_Values.find(key);
            return it != m_Values.end() && std::holds_alternative<T>(it->second);
        }
        const Map& KeyValueMap() const { return m_Values; }
        std::size_t Size() const { return m_Values.size(); }
        bool Empty() const { return m_Values.empty(); }

        // WorkManager's format (version 1). Throws std::length_error past kMaxDataBytes.
        std::vector<std::uint8_t> ToByteArray() const;
        // Empty bytes: an empty Data. Throws on another format or past kMaxDataBytes; bytes that
        // end early give the values read until then (as WorkManager does).
        static Data FromByteArray(std::span<const std::uint8_t> bytes);

        bool operator==(const Data&) const = default;

    private:
        template<typename T>
        T Get(std::string_view key, T defaultValue) const {
            auto it = m_Values.find(key);
            if (it == m_Values.end()) return defaultValue;
            const T* v = std::get_if<T>(&it->second);
            return v ? *v : defaultValue;
        }
        template<typename T>
        std::optional<T> GetOptional(std::string_view key) const {
            auto it = m_Values.find(key);
            if (it == m_Values.end()) return std::nullopt;
            const T* v = std::get_if<T>(&it->second);
            return v ? std::optional<T>(*v) : std::nullopt;
        }
        Map m_Values;
    };

    // workDataOf(pairs): a string literal is a string, an int an Int, a long long a Long.
    Data WorkDataOf(std::initializer_list<std::pair<std::string, Data::Value>> pairs);

    // --- input mergers --------------------------------------------------------------------------

    // Combines a work's own input with its prerequisites' outputs (its own first), when a work in
    // a chain is unblocked (InputMerger). Periodic work takes its input as is.
    using InputMerger = kiln::Function<Data(const std::vector<Data>& inputs)>;
    // OverwritingInputMerger (the default): every key, a later input's value replacing an
    // earlier one's.
    Data OverwritingInputMerger(const std::vector<Data>& inputs);
    // ArrayCreatingInputMerger: every key's values as one array; values of one type, or arrays
    // of it, concatenate (a null joins string arrays). Throws std::invalid_argument when a key's
    // values have different types.
    Data ArrayCreatingInputMerger(const std::vector<Data>& inputs);

    // The names WorkRequest::inputMerger takes for them; an empty name is the overwriting one.
    inline constexpr std::string_view kOverwritingInputMerger = "overwriting";
    inline constexpr std::string_view kArrayCreatingInputMerger = "array-creating";
    // Registers a merger by name (InputMergerFactory), the way workers are: the name is what a
    // scheduled work keeps.
    void RegisterInputMerger(std::string name, InputMerger merger);

    namespace detail {
        // Merges with the named merger. Throws std::invalid_argument for an unknown name.
        Data MergeInputs(std::string_view mergerName, const std::vector<Data>& inputs);
    }

}
