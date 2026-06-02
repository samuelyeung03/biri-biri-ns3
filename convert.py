import base64
import io
import re
from bs4 import BeautifulSoup
from pptx import Presentation
from pptx.util import Inches, Pt
from pptx.enum.text import MSO_AUTO_SIZE, PP_ALIGN
from pptx.dml.color import RGBColor

def get_text_from_html(element):
    if not element:
        return ""
    text = element.get_text(separator=' ', strip=True)
    return text

def main():
    prs = Presentation()
    
    with open('presentation.html', 'r', encoding='utf-8') as f:
        html_content = f.read()
        
    soup = BeautifulSoup(html_content, 'html.parser')
    slides = soup.find_all('section')
    
    for i, slide in enumerate(slides):
        if slide.find('h1'):
            layout = prs.slide_layouts[0]
        elif slide.find('img'):
            layout = prs.slide_layouts[5]
        else:
            layout = prs.slide_layouts[1]
            
        prs_slide = prs.slides.add_slide(layout)
        shapes = prs_slide.shapes
        
        # Handle H1 Title
        h1 = slide.find('h1')
        if h1:
            title_shape = shapes.title
            title_shape.text = h1.get_text(separator='\n', strip=True)
            title_shape.text_frame.auto_size = MSO_AUTO_SIZE.TEXT_TO_FIT_SHAPE
            
            subtitle = slide.find('p', class_='subtitle')
            if subtitle and len(shapes.placeholders) > 1:
                tf = shapes.placeholders[1].text_frame
                tf.text = get_text_from_html(subtitle)
                tf.auto_size = MSO_AUTO_SIZE.TEXT_TO_FIT_SHAPE
                
                footer = slide.find_all('p')
                if len(footer) > 1:
                    tb = shapes.add_textbox(Inches(1), Inches(6.5), Inches(8), Inches(1))
                    tb.text = get_text_from_html(footer[-1])
                    for p in tb.text_frame.paragraphs:
                        p.font.size = Pt(12)
            continue
            
        # Handle H2 Title
        h2 = slide.find('h2')
        if h2:
            title_shape = shapes.title
            title_shape.text = get_text_from_html(h2)
            title_shape.text_frame.auto_size = MSO_AUTO_SIZE.TEXT_TO_FIT_SHAPE
            
        # Handle content
        if slide.find('img'):
            img_tag = slide.find('img')
            src = img_tag.get('src', '')
            if src.startswith('data:image'):
                header, encoded = src.split(",", 1)
                data = base64.b64decode(encoded)
                image_stream = io.BytesIO(data)
                
                # Make image fit within bounds (below title)
                pic = shapes.add_picture(image_stream, Inches(0.5), Inches(1.8), width=Inches(9))
                # Adjust height if it overflows
                if pic.height > Inches(5.0):
                    ratio = pic.width / pic.height
                    pic.height = Inches(5.0)
                    pic.width = int(pic.height * ratio)
                    # Center the image horizontally
                    pic.left = int((Inches(10) - pic.width) / 2)
                    
        else:
            if len(shapes.placeholders) > 1:
                body_shape = shapes.placeholders[1]
                tf = body_shape.text_frame
                tf.clear()
                tf.word_wrap = True
                tf.auto_size = MSO_AUTO_SIZE.TEXT_TO_FIT_SHAPE
                
                for elem in slide.find_all(['ul', 'ol', 'p', 'h3', 'table', 'div']):
                    if elem.name in ['ul', 'ol']:
                        for li in elem.find_all('li', recursive=False):
                            p = tf.add_paragraph()
                            p.text = get_text_from_html(li)
                            p.level = 0
                            p.font.size = Pt(18)
                    elif elem.name == 'p' and elem.parent.name == 'section':
                        p = tf.add_paragraph()
                        p.text = get_text_from_html(elem)
                        p.font.size = Pt(16)
                    elif elem.name == 'h3':
                        p = tf.add_paragraph()
                        p.text = get_text_from_html(elem)
                        p.font.bold = True
                        p.font.size = Pt(20)
                    elif elem.name == 'div' and ('dilemma-box' in elem.get('class', []) or 'solution-box' in elem.get('class', [])):
                        p = tf.add_paragraph()
                        p.text = get_text_from_html(elem)
                        p.font.bold = True
                        p.font.size = Pt(18)
                        
                    elif elem.name == 'table':
                        rows = elem.find_all('tr')
                        if rows:
                            cols = len(rows[0].find_all(['th', 'td']))
                            # Create table lower on the slide
                            table_shape = shapes.add_table(len(rows), cols, Inches(0.5), Inches(2.0), Inches(9), Inches(3.5))
                            table = table_shape.table
                            for r_idx, row in enumerate(rows):
                                cells = row.find_all(['th', 'td'])
                                for c_idx, cell in enumerate(cells):
                                    if c_idx < cols:
                                        cell_tf = table.cell(r_idx, c_idx).text_frame
                                        cell_tf.text = get_text_from_html(cell)
                                        cell_tf.word_wrap = True
                                        for para in cell_tf.paragraphs:
                                            para.font.size = Pt(12)
                        
    prs.save('presentation.pptx')
    print("Successfully converted to presentation.pptx")

if __name__ == '__main__':
    main()
