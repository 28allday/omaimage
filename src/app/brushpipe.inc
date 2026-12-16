// GIH library drafts reuse the bitmap dialog for a private copy of one frame.
bool ResourceModel::pipeChanged(int result)
{
    if(result) {
        m_draftError=result==2 ? tr("Choose One sequence before adding or removing frames from a multi-axis brush.")
            : tr("Could not change this brush. Use 1–256 frames, at most 4096 pixels per side and 32 million pixels altogether. Your draft is still available.");
        emit draftChanged();return false;
    }
    m_pipeFrames.clear();m_pipePreviews.clear();
    for(int i=0;i<oma_brush_pipe_count(m_pipeEditor);++i) {
        OmaBrushEditor *frame=oma_brush_pipe_frame(m_pipeEditor,i);int w=0,h=0,color=0,spacing=25;
        std::unique_ptr<unsigned char,decltype(&std::free)> rgba(oma_brush_editor_pixels(frame,&w,&h,&color,&spacing),&std::free);
        QImage image=rgba ? QImage(rgba.get(),w,h,w*4,QImage::Format_RGBA8888).copy() : QImage();
        oma_brush_editor_free(frame);
        if(image.isNull()) {m_draftError=tr("Could not read a frame of this brush.");emit draftChanged();return false;}
        bool ink=false;for(qsizetype j=3;j<image.sizeInBytes();j+=4)if(image.constBits()[j]) {ink=true;break;}
        m_pipeFrames<<QVariantMap{{"index",i},{"width",w},{"height",h},{"color",bool(color)},{"hasInk",ink}};
        m_pipePreviews<<(w<=256 && h<=256 ? image : image.scaled(256,256,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    }
    m_draftError.clear();++m_draftRevision;emit draftChanged();return true;
}

QVariantMap ResourceModel::pipeDraft() const
{
    QVariantList layout;int ranks[4],modes[4];const int dim=oma_brush_pipe_get_layout(m_pipeEditor,ranks,modes);
    for(int i=0;i<dim;++i)layout<<QVariantMap{{"rank",ranks[i]},{"mode",modes[i]}};
    bool ink=false;for(const auto &f:m_pipeFrames)ink|=f.toMap().value("hasInk").toBool();
    return {{"frames",m_pipeFrames},{"layout",layout},{"spacing",oma_brush_pipe_spacing(m_pipeEditor)},
        {"updates",!m_pipeCopy && bool(oma_brush_editor_can_update(m_pipeEditor))},{"hasInk",ink},
        {"frameEditing",m_bitmapForPipe}};
}

QImage ResourceModel::pipeFramePreview(int frame) const
{
    if(frame>=0 && frame<m_pipePreviews.size())return m_pipePreviews[frame];
    QImage empty(1,1,QImage::Format_RGBA8888);empty.fill(Qt::transparent);return empty;
}

bool ResourceModel::openPipe(OmaBrushEditor *editor,const QString &base,bool copy)
{
    if(!editor) {m_draftError=tr("Choose a brush with 1–256 frames, at most 4096 pixels per side and 32 million pixels altogether.");emit draftChanged();return false;}
    cancelBrush();cancelBitmapBrush();cancelPipeBrush();m_pipeEditor=editor;m_pipeCopy=copy;
    m_pipeOriginal=oma_brush_editor_clone(editor);
    if(!pipeChanged())return false;
    QString name=base;
    if(copy)for(int suffix=2;;++suffix) {
        bool exists=false;for(int i=0;i<count();++i)if(name==QString::fromUtf8(oma_res_name(0,i))) {exists=true;break;}
        if(!exists)break;name=base+QStringLiteral(" %1").arg(suffix);
    }
    emit pipeBrushEditorOpened(name);return true;
}

bool ResourceModel::beginPipeBrush(int index,bool duplicate)
{
    if(m_kind!=0 || !oma_brush_is_pipe(index))return false;
    OmaBrushEditor *editor=oma_brush_editor_new(index);
    const bool copy=duplicate || !oma_brush_editor_can_update(editor);
    QString name=QString::fromUtf8(oma_res_name(0,index));if(copy)name+=tr(" copy");
    return openPipe(editor,name,copy);
}

bool ResourceModel::newPipeBrush()
{
    if(m_kind!=0)return false;
    if(oma_brush_is_pipe(currentIndex()))return beginPipeBrush(currentIndex(),true);
    return openPipe(oma_brush_pipe_new(currentIndex()),tr("Multi-tip Brush"),true);
}

void ResourceModel::cancelPipeBrush()
{
    if(m_bitmapForPipe)cancelBitmapBrush();
    oma_brush_editor_free(m_pipeEditor);oma_brush_editor_free(m_pipeOriginal);m_pipeEditor=m_pipeOriginal=nullptr;
    m_pipeFrames.clear();m_pipePreviews.clear();m_draftError.clear();emit draftChanged();
}

void ResourceModel::resetPipeBrush()
{
    if(!m_pipeOriginal || m_bitmapForPipe)return;
    OmaBrushEditor *original=oma_brush_editor_clone(m_pipeOriginal);if(!original)return;
    oma_brush_editor_free(m_pipeEditor);m_pipeEditor=original;pipeChanged();
}

bool ResourceModel::savePipeBrush(const QString &name)
{
    if(m_bitmapForPipe)return false;
    if(!pipeDraft().value("hasInk").toBool()) {m_draftError=tr("Add at least one frame with visible marks before saving.");emit draftChanged();return false;}
    char error[1024]={};const int index=oma_brush_editor_save(m_pipeEditor,name.trimmed().toUtf8().constData(),m_pipeCopy,error,sizeof(error));
    if(index<0) {m_draftError=QString::fromUtf8(error);emit draftChanged();return false;}
    cancelPipeBrush();m_filter.clear();rebuild();emit selected(m_kind,index);return true;
}

bool ResourceModel::editPipeFrame(int index)
{
    OmaBrushEditor *frame=oma_brush_pipe_frame(m_pipeEditor,index);if(!frame)return false;
    int w=0,h=0,color=0,spacing=25;
    std::unique_ptr<unsigned char,decltype(&std::free)> rgba(oma_brush_editor_pixels(frame,&w,&h,&color,&spacing),&std::free);
    QImage base=rgba ? QImage(rgba.get(),w,h,w*4,QImage::Format_RGBA8888).copy() : QImage();
    if(base.isNull()) {oma_brush_editor_free(frame);return false;}
    cancelBitmapBrush();m_bitmapEditor=frame;m_bitmapSource=base;m_bitmapEditing=true;m_bitmapColor=color;
    m_bitmapInitialSpacing=std::clamp(spacing,1,500);m_bitmapForPipe=true;m_pipeFrameEditing=index;
    resetBitmapBrush();emit bitmapBrushEditorOpened(tr("Frame %1").arg(index+1));return true;
}

bool ResourceModel::capturePipeFrame(bool selection)
{
    if(!m_pipeEditor || pipeDraft().value("layout").toList().size()>1)return pipeChanged(2);
    cancelBitmapBrush();m_bitmapSpacing=oma_brush_pipe_spacing(m_pipeEditor);
    if(!captureBitmapBrush(selection))return false;
    m_bitmapForPipe=true;m_pipeFrameEditing=-1;emit draftChanged();
    emit bitmapBrushEditorOpened(tr("New Frame"));return true;
}

bool ResourceModel::addPipeFrame(int index)
{
    if(!m_pipeEditor || m_bitmapForPipe)return false;
    OmaBrushEditor *container=oma_brush_pipe_new(index);
    OmaBrushEditor *frame=oma_brush_pipe_frame(container,0);oma_brush_editor_free(container);
    if(!frame)return pipeChanged(1);
    oma_brush_editor_set_spacing(frame,oma_brush_pipe_spacing(m_pipeEditor));
    const int result=oma_brush_pipe_set_frame(m_pipeEditor,-1,frame);oma_brush_editor_free(frame);return pipeChanged(result);
}

bool ResourceModel::duplicatePipeFrame(int index)
{
    if(m_bitmapForPipe)return false;OmaBrushEditor *frame=oma_brush_pipe_frame(m_pipeEditor,index);if(!frame)return false;
    const int result=oma_brush_pipe_set_frame(m_pipeEditor,-1,frame);oma_brush_editor_free(frame);return pipeChanged(result);
}

bool ResourceModel::removePipeFrame(int index)
{return !m_bitmapForPipe && pipeChanged(oma_brush_pipe_remove(m_pipeEditor,index));}

bool ResourceModel::movePipeFrame(int from,int to)
{return !m_bitmapForPipe && pipeChanged(oma_brush_pipe_move(m_pipeEditor,from,to));}

bool ResourceModel::setPipeLayout(const QVariantList &layout)
{
    if(!m_pipeEditor || m_bitmapForPipe || layout.isEmpty() || layout.size()>4)return false;
    int ranks[4],modes[4];
    for(int i=0;i<layout.size();++i) {const auto d=layout[i].toMap();bool r=false,m=false;ranks[i]=d.value("rank").toInt(&r);modes[i]=d.value("mode").toInt(&m);if(!r || !m)return false;}
    if(oma_brush_pipe_set_layout(m_pipeEditor,layout.size(),ranks,modes)) {
        m_draftError=tr("Use 1–4 axes, each with 1–256 slots. Their product must cover every frame and must not exceed 65,536.");emit draftChanged();return false;
    }
    return pipeChanged();
}

void ResourceModel::setPipeSpacing(int spacing)
{
    if(m_bitmapForPipe)return;
    if(!oma_brush_pipe_set_spacing(m_pipeEditor,spacing)) {m_draftError.clear();emit draftChanged();}
}

int ResourceModel::previewPipeFrame(double pressure,double direction,double velocity,double xtilt,double ytilt,bool reset)
{return oma_brush_pipe_pick(m_pipeEditor,pressure,direction,velocity,xtilt,ytilt,reset);}

QVariantList ResourceModel::pipeSources() const
{
    QVariantList sources;if(m_kind!=0)return sources;
    for(int i=0;i<count();++i)if(oma_brush_editable(i) && !oma_brush_is_pipe(i))
        sources<<QVariantMap{{"name",QString::fromUtf8(oma_res_name(0,i))},{"index",i}};
    return sources;
}
