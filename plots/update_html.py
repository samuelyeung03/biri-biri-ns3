import base64
import re

html_path = '/home/samuelyeung03/ns3/biri-biri-ns3/presentation.html'
img_path = '/home/samuelyeung03/ns3/biri-biri-ns3/plots/claim_b1_final.png'

with open(img_path, 'rb') as f:
    b64_data = base64.b64encode(f.read()).decode('utf-8')

with open(html_path, 'r', encoding='utf-8') as f:
    html = f.read()

# The HTML has Slide 4: Claim B1
# We want to replace the base64 data for the img in that slide.
# We'll use regex to find the img tag after "Claim B1: High maxPeers Forces High Latency"

pattern = re.compile(r'(<h2>Claim B1: High maxPeers Forces High Latency</h2>\s*<img src="data:image/png;base64,)([^"]+)(")')
def repl(m):
    return m.group(1) + b64_data + m.group(3)

new_html, count = pattern.subn(repl, html, count=1)
if count > 0:
    with open(html_path, 'w', encoding='utf-8') as f:
        f.write(new_html)
    print("Successfully updated the image in presentation.html!")
else:
    print("Failed to find the image tag for Claim B1.")
