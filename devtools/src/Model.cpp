#include "Model.h"

#include <kiln/runtime/Task.h>

#include <charconv>
#include <cstdio>
#include <iostream>
#include <string_view>
#include <thread>

namespace devtools {

    namespace {
        // Fields with tabs between them, taken from the front.
        struct Fields {
            std::string_view rest;
            std::string_view Next() {
                const auto end = std::min(rest.find('\t'), rest.size());
                const auto field = rest.substr(0, end);
                rest.remove_prefix(std::min(end + 1, rest.size()));
                return field;
            }
            template<typename T> T Number() {
                const auto field = Next();
                T value{};
                std::from_chars(field.data(), field.data() + field.size(), value);
                return value;
            }
        };

        void Say(std::string_view line) {
            std::printf("%.*s\n", int(line.size()), line.data());
            std::fflush(stdout);
        }

        std::shared_ptr<const Tree> ReadTree(const std::vector<std::string>& lines) {
            auto tree = std::make_shared<Tree>();
            tree->reserve(lines.size());
            std::vector<int> open;
            for (const std::string& line : lines) {
                Fields f{ line };
                Part p;
                p.depth = f.Number<int>();
                p.id = f.Next();
                p.own = f.Next() == "1";
                p.name = f.Next();
                p.place = f.Next();
                p.path = f.Next();
                p.line = f.Number<int>();
                p.runs = f.Number<std::uint32_t>();
                const bool placed = !f.rest.starts_with('\t');
                const float x = f.Number<float>(), y = f.Number<float>(), w = f.Number<float>(), h = f.Number<float>();
                if (placed) p.bounds = { x, y, x + w, y + h };
                p.text = f.Next();
                while (!open.empty() && (*tree)[std::size_t(open.back())].depth >= p.depth) open.pop_back();
                p.parent = open.empty() ? -1 : open.back();
                open.push_back(int(tree->size()));
                tree->push_back(std::move(p));
            }
            return tree;
        }

        void Take(const std::string& line, std::vector<std::string> more) {
            Model& m = TheModel();
            Fields f{ line };
            const auto what = f.Next();
            if (what == "app") {
                m.app.Set(std::string(f.Next()));
                m.frames.clear();
                m.framesChanged.Set(m.framesChanged.Peek() + 1);
                m.selected.Set("");
                m.picking.Set(false);
            } else if (what == "gone") {
                m.app.Set("");
            } else if (what == "tree") {
                m.tree.Set(ReadTree(more));
            } else if (what == "frame") {
                Frame frame;
                frame.number = f.Number<std::uint64_t>();
                frame.at = f.Number<double>();
                for (float& p : frame.phases) p = f.Number<float>();
                frame.wait = f.Number<float>();
                frame.runs = f.Number<int>();
                m.frames.push_back(frame);
                if (m.frames.size() > 3000) m.frames.pop_front();
                m.framesChanged.Set(m.framesChanged.Peek() + 1);
            } else if (what == "log") {
                LogLine l;
                const auto level = f.Next();
                if (!level.empty()) l.level = level[0];
                l.tag = f.Next();
                l.message = f.rest;
                m.log.push_back(std::move(l));
                if (m.log.size() > 10000) { m.log.pop_front(); ++m.logDropped; }
                m.logChanged.Set(m.logChanged.Peek() + 1);
            } else if (what == "picked") {
                m.picking.Set(false);
                m.selected.Set(std::string(f.Next()));
            }
        }
    }

    Model& TheModel() {
        static Model model;
        return model;
    }

    void Model::Select(const std::string& id) {
        selected.Set(id);
        Say("select\t" + id);
    }
    void Model::Pick(bool on) {
        picking.Set(on);
        Say(on ? "pick\ton" : "pick\toff");
    }
    void Model::Open(const Part& part) { Say("open\t" + part.path + "\t" + std::to_string(part.line)); }
    void Model::Show(View view) { Say(view == View::Inspector ? "view\tinspector" : view == View::Performance ? "view\tperformance" : "view\tlogs"); }

    void Listen() {
        auto& main = kiln::rt::Dispatcher::Main();
        std::thread([&main] {
            std::string line;
            while (std::getline(std::cin, line)) {
                std::vector<std::string> more;
                if (line.starts_with("tree\t")) {
                    // A tree's parts are the lines after it.
                    more.resize(std::size_t(std::atoi(line.c_str() + 5)));
                    for (auto& l : more) std::getline(std::cin, l);
                }
                main.PostFromAnyThread([line, more = std::move(more)] { Take(line, more); });
            }
            std::_Exit(0);   // the kiln program is gone
        }).detach();
    }
}
