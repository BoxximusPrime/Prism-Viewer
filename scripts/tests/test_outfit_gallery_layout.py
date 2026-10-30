"""Exercise the production gallery sizing and card geometry across window widths."""
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


def main():
    source = (ROOT / 'indra/newview/lloutfitgallery.cpp').read_text(encoding='utf-8')
    code = r'''
#include <algorithm>
#include <cassert>
using S32 = int;
template<class T> T llmax(T a,T b) { return std::max(a,b); }
template<class T> T llclamp(T v,T a,T b) { return std::clamp(v,a,b); }
int gScrollbarSize=16, gColumns=2, gSavedSettings=0;
template<class T> struct LLUICachedControl {
    LLUICachedControl(const char*,T) {}
    operator T() const { return gScrollbarSize; }
};
template<class T> struct LLCachedControl {
    LLCachedControl(int,const char*,T) {}
    operator T() const { return gColumns; }
};
struct LLRect {
    int left,top,right,bottom;
    LLRect(int l=0,int t=0,int r=0,int b=0):left(l),top(t),right(r),bottom(b){}
    int getWidth() const { return right-left; }
    int getHeight() const { return top-bottom; }
};
struct View {
    LLRect rect; bool visible=true; int size=-1,border=1;
    void setShape(LLRect r) { rect=r; }
    void setVisible(bool v) { visible=v; }
    LLRect getRect() const { return rect; }
    int getSize() const { return size; }
    int getBorderWidth() const { return border; }
};
struct LLScrollContainer:View {
    LLRect doc; bool mHideScrollbar=false; int mSize=-1;
    LLRect getScrolledViewRect() const { return doc; }
    void calcVisibleSize(S32*,S32*,bool*,bool*) const;
};
struct LLPanel { void reshape(int,int,bool) {} };
struct LLOutfitGallery {
    View* mScrollPanel=nullptr;
    int mGalleryWidth=0,mHorizontalGap=12,mItemsInRow=2,mItemWidth=150;
    int mItemHeight=175,mRowPanelHeight=180,mRowPanelWidth=0;
    S32 getAvailableWidth() const;
    void updateGalleryWidth();
};
struct LLOutfitGalleryItem:LLPanel {
    View *mPreviewIcon,*mTextBgPanel,*mOutfitNameText,*mOutfitWornText;
    void reshape(S32,S32,bool);
};
'''
    code += function(source, 'S32 LLOutfitGallery::getAvailableWidth() const')
    code += function(source, 'void LLOutfitGallery::updateGalleryWidth()')
    code += function(source, 'void LLOutfitGalleryItem::reshape(')
    scroll_source = (ROOT / 'indra/llui/llscrollcontainer.cpp').read_text(encoding='utf-8')
    code += function(scroll_source, 'void LLScrollContainer::calcVisibleSize(')
    code += r'''
int main() {
    LLOutfitGallery gallery;
    gallery.updateGalleryWidth(); // safe before postBuild
    LLScrollContainer scroll;
    View photo,caption,name,worn;
    gallery.mScrollPanel=&scroll;
    LLOutfitGalleryItem item;
    item.mPreviewIcon=&photo; item.mTextBgPanel=&caption;
    item.mOutfitNameText=&name; item.mOutfitWornText=&worn;
    for (int columns_setting : {2,3,0,99})
    for (int scrollbar_size : {-1,0,16,24})
    for (int theme_size : {12,16,24})
    for (int border : {0,1,2})
    for (int width=180;width<=2560;++width) {
        gColumns=columns_setting;
        gScrollbarSize=theme_size;
        scroll.mSize=scroll.size=scrollbar_size;
        scroll.border=border;
        scroll.rect=LLRect(0,600,width,0);
        gallery.updateGalleryWidth();
        int columns=gallery.mItemsInRow, card=gallery.mItemWidth;
        assert(columns==std::clamp(columns_setting,2,3) && card>0);
        int used=columns*card+(columns-1)*gallery.mHorizontalGap;
        assert(used<=gallery.mGalleryWidth);
        assert(gallery.mGalleryWidth-used<columns);
        for (int height : {0,100,600,1200}) {
            scroll.doc=LLRect(0,height,gallery.mGalleryWidth,0);
            int visible_width,visible_height; bool horizontal,vertical;
            scroll.calcVisibleSize(&visible_width,&visible_height,&horizontal,&vertical);
            assert(!horizontal);
            assert(gallery.mGalleryWidth<=visible_width);
        }
        item.reshape(card,gallery.mItemHeight,true);
        assert(photo.rect.getWidth()==photo.rect.getHeight());
        assert(photo.rect.left>=3 && photo.rect.right<=card-3);
        assert(photo.rect.bottom>caption.rect.top);
        assert(caption.rect.getWidth()==name.rect.getWidth());
        assert(!worn.visible);
        gallery.updateGalleryWidth();
        assert(gallery.mItemsInRow==columns && gallery.mItemWidth==card);
    }
}
'''
    with tempfile.TemporaryDirectory() as directory:
        cpp = Path(directory) / 'gallery.cpp'
        exe = Path(directory) / 'gallery.exe'
        cpp.write_text(code)
        subprocess.run(['g++', '-std=c++17', str(cpp), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    ET.parse(ROOT / 'indra/newview/skins/default/xui/en/panel_outfit_gallery_item.xml')
    menu = ET.parse(ROOT / 'indra/newview/skins/default/xui/en/menu_outfit_gallery_sort.xml')
    for columns in (2, 3):
        entry = menu.find(f"menu_item_check[@name='columns_{columns}']")
        assert entry.find('on_click').get('parameter') == f'columns_{columns}'
        assert entry.find('on_check').get('parameter') == f'columns_{columns}'
    settings = ET.parse(ROOT / 'indra/newview/app_settings/settings.xml').getroot().find('map')
    entries = list(settings)
    setting = next(entries[i+1] for i, e in enumerate(entries) if e.text == 'OutfitGalleryColumns')
    values = list(setting)
    assert next(values[i+1].text for i, e in enumerate(values) if e.text == 'Value') == '2'
    assert next(values[i+1].text for i, e in enumerate(values) if e.text == 'Persist') == '1'
    print('PASS: 342,864 layouts; actual scrollbar calculation reports no horizontal overflow; 2/3 columns, invalid settings, card geometry, persisted default and menu wiring.')


if __name__ == '__main__':
    main()
