// Scale the images in each .figure-row.pair to the same height: give each item a share
// of the row width proportional to its image's aspect ratio (see main.scss).
document.querySelectorAll('.figure-row.pair').forEach(function (row) {
  Array.prototype.forEach.call(row.children, function (item) {
    var img = item.querySelector('img');
    if (!img) return;
    function size() {
      if (img.naturalWidth && img.naturalHeight) {
        item.style.flexGrow = img.naturalWidth / img.naturalHeight;
      }
    }
    if (img.complete) size();
    else img.addEventListener('load', size);
  });
});
