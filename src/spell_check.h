#pragma once
// Spelling: the Windows spell checker (in the person's Windows display language, with their own dictionary), and the element
// that underlines misspelt words in the text field just before it.
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include <RmlUi/Core/Geometry.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace prism {
struct Misspelling {std::size_t begin=0,end=0;}; // byte offsets into the UTF-8 text

// Each call is on the UI thread. When Windows has no spell checker for the language, nothing is ever misspelt.
std::vector<Misspelling> misspellings(std::string_view text);
std::vector<std::string> spelling_suggestions(std::string_view word,std::size_t most=6);
void spelling_add(std::string_view word);    // to the person's Windows dictionary, for every program
void spelling_ignore(std::string_view word); // until the viewer closes

// <prism-spellcheck /> right after an <input type="text">: draws a wave under its misspelt words (except the one being typed).
// A one-line <input> or a multi-line <textarea>, whichever the element is.
inline Rml::ElementFormControl* text_field(Rml::Element* element) {
    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(element))return input;
    return dynamic_cast<Rml::ElementFormControlTextArea*>(element);
}
inline void text_field_selection(Rml::Element* element,int* start,int* end) {
    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(element))input->GetSelection(start,end,nullptr);
    else if(auto* area=dynamic_cast<Rml::ElementFormControlTextArea*>(element))area->GetSelection(start,end,nullptr);
}
inline void text_field_select(Rml::Element* element,int start,int end) {
    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(element))input->SetSelectionRange(start,end);
    else if(auto* area=dynamic_cast<Rml::ElementFormControlTextArea*>(element))area->SetSelectionRange(start,end);
}

class UiSpellcheck final : public Rml::Element {
public:
    explicit UiSpellcheck(const Rml::String& tag) : Element(tag) {}
    struct Hit {std::string word;std::size_t begin=0,end=0;};
    // The misspelt word under a point (window pixels), as last drawn.
    std::optional<Hit> HitTest(Rml::Vector2f point) const;
    Rml::Element* Target() const {return GetPreviousSibling();}
protected:
    void OnRender() override;
    void OnDpRatioChange() override {key_.clear();}
private:
    struct Mark {Rml::Vector2f position,size;Hit hit;};
    std::optional<std::string> checked_; // the text the misspellings are for
    unsigned generation_=0;              // of the dictionary they were found with
    std::vector<Misspelling> found_;
    std::vector<Mark> marks_;            // relative to the text's absolute offset
    std::string key_;                    // what the marks were laid out from
    Rml::Vector2f origin_;
    Rml::Geometry geometry_;
};
}
