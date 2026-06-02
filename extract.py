import re
from bs4 import BeautifulSoup

with open('/home/samuelyeung03/ns3/biri-biri-ns3/presentation.html', 'r') as f:
    html = f.read()

html = re.sub(r'<img[^>]*>', '', html)
soup = BeautifulSoup(html, 'html.parser')
print(soup.get_text())
